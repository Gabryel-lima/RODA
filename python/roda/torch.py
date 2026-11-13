"""Adaptador do PyTorch para o RODA (D-021): multiplicações de um modelo divididas entre as GPUs.

Uso típico, com um modelo pronto::

    import torch, roda, roda.torch as rt
    ctx = roda.Context(remotes=["192.168.50.125:7700"])
    model = ...                      # qualquer torch.nn.Module já treinado
    trocadas = rt.offload_linears(model, ctx, gpu_only=True)
    with torch.no_grad():
        y = model(x)                 # as camadas nn.Linear rodam nas placas do RODA
    print(ctx.last_shares)

Tipos: ``float32`` (e qualquer outro, que vira float32) e, em meia precisão, ``torch.float16`` e
``torch.bfloat16`` (D-026): os dois operandos têm de ter o mesmo tipo e **só metade dos bytes** vai aos dispositivos.

Pesos residentes (D-033): cada :class:`Linear` guarda os pesos num :class:`roda.Tensor`, que sobe a cada dispositivo
uma vez e fica lá; só as ativações viajam a cada chamada. A camada recria o tensor quando os pesos mudam (pelo contador
de versão do PyTorch). ``resident=False`` volta ao envio a cada chamada.

Limites: só **inferência**. O resultado sai destacado do grafo (sem gradiente): treinar com estas
camadas não atualiza os pesos. Cada chamada copia as ativações para o host e de volta. Uma alteração feita por
``weight.data`` não mexe no contador de versão: depois dela, chame :meth:`Linear.refresh`.
"""

from __future__ import annotations

import numpy as np
import torch

from . import Context

__all__ = ["matmul", "Linear", "offload_linears"]


#: Tipos de meia precisão aceitos (D-026) e o nome de cada um na API do RODA.
_HALF = {torch.float16: "float16", torch.bfloat16: "bfloat16"}


def _to_numpy(t: "torch.Tensor"):
    """Tensor -> array float32 no host, sem gradiente."""
    return t.detach().to(device="cpu", dtype=torch.float32).contiguous().numpy()


def _to_bits(t: "torch.Tensor"):
    """Tensor de meia precisão -> os bits (``uint16``) no host; serve a float16 e a bfloat16 sem o ``ml_dtypes``."""
    return t.detach().to("cpu").contiguous().view(torch.int16).numpy().view(np.uint16)


def _half_kind(a: "torch.Tensor", b: "torch.Tensor"):
    """``"float16"``, ``"bfloat16"`` ou None (cálculo em float32). Um só em meia precisão é erro."""
    ka, kb = _HALF.get(a.dtype), _HALF.get(b.dtype)
    if ka is None and kb is None:
        return None
    if ka != kb:
        raise ValueError(f"roda: mixed dtypes {a.dtype} and {b.dtype}: both operands must have the same half-precision type")
    return ka


def matmul(ctx: Context, a: "torch.Tensor", b: "torch.Tensor", **kwargs) -> "torch.Tensor":
    """``a @ b`` calculado pelos dispositivos do RODA.

    :param ctx: contexto aberto.
    :param a: tensor ``(..., m, k)`` (ou ``(k,)``).
    :param b: tensor ``(k, n)``.
    :param kwargs: repassado a :meth:`roda.Context.matmul` (``parts``, ``gpu_only``, ``only``,
        ``max_attempts``).
    :return: tensor no dispositivo e no tipo de ``a``, sem gradiente. Se os dois são ``float16`` (ou os dois
        ``bfloat16``), o cálculo é em meia precisão; um só deles em meia precisão é ``ValueError``.
    """
    kind = _half_kind(a, b)
    if kind is not None:
        out = ctx.matmul_bits(_to_bits(a), _to_bits(b), kind, **kwargs)
        return torch.from_numpy(out.view(np.int16)).view(a.dtype).to(a.device)
    out = ctx.matmul(_to_numpy(a), _to_numpy(b), **kwargs)
    return torch.from_numpy(out).to(device=a.device, dtype=a.dtype)


class Linear(torch.nn.Module):
    """Uma ``torch.nn.Linear`` cuja multiplicação roda no RODA.

    :param ctx: contexto aberto (tem de continuar aberto enquanto a camada for usada).
    :param linear: a camada original; os pesos continuam sendo os dela.
    :param resident: True (padrão) guarda os pesos nos dispositivos entre chamadas (D-033): uma cópia no host e uma em
        cada dispositivo que já calculou com eles, refeitas quando os pesos mudam. False envia os pesos a cada chamada.
    :param kwargs: repassado a :meth:`roda.Context.matmul` em toda chamada.
    """

    def __init__(self, ctx: Context, linear: "torch.nn.Linear", resident: bool = True, **kwargs):
        super().__init__()
        self.ctx = ctx
        self.inner = linear
        self.resident = resident
        self.kwargs = kwargs
        self._tensor = None  # roda.Tensor com weight.T, no tipo da última chamada; None antes da primeira
        self._tensor_key = None  # o que identifica os pesos que estão em _tensor (veja _weights)

    def _weights(self, kind: str):
        """O :class:`roda.Tensor` com ``weight.T`` no tipo ``kind``, recriado se os pesos ou o tipo mudaram.

        A chave junta o objeto do peso, o contador de versão (sobe em toda alteração no lugar: passo do otimizador,
        ``load_state_dict``, ``mul_``...), o endereço dos dados e a forma. Uma escrita por ``weight.data`` não mexe no
        contador: para ela existe :meth:`refresh`.
        """
        w = self.inner.weight
        key = (kind, id(w), w._version, w.data_ptr(), tuple(w.shape))
        if self._tensor is None or self._tensor_key != key or self._tensor.closed:
            self.refresh()
            wt = w.t().contiguous()
            self._tensor = self.ctx.tensor(_to_numpy(wt)) if kind == "float32" else self.ctx.tensor_bits(_to_bits(wt), kind)
            self._tensor_key = key
        return self._tensor

    def refresh(self) -> None:
        """Descarta os pesos residentes; a próxima chamada os envia de novo. Para depois de alterar ``weight.data``."""
        if self._tensor is not None:
            self._tensor.close()
        self._tensor = None
        self._tensor_key = None

    def forward(self, x: "torch.Tensor") -> "torch.Tensor":
        if self.resident:
            kind = _half_kind(x, self.inner.weight) if x.dtype in _HALF else None  # um só em meia precisão: ValueError
            if kind is not None:
                bits = self.ctx.matmul_bits(_to_bits(x), self._weights(kind), kind, **self.kwargs)
                out = torch.from_numpy(bits.view(np.int16)).view(x.dtype).to(x.device)
                return out if self.inner.bias is None else out + self.inner.bias.detach().to(device=out.device, dtype=out.dtype)
            res = self.ctx.matmul(_to_numpy(x), self._weights("float32"), **self.kwargs)
            if self.inner.bias is not None:
                res = res + _to_numpy(self.inner.bias)
            return torch.from_numpy(res).to(device=x.device, dtype=x.dtype)
        if x.dtype in _HALF:  # meia precisão: pesos no mesmo tipo (senão ValueError); o viés soma no host, no tipo do resultado
            out = matmul(self.ctx, x, self.inner.weight.t().contiguous(), **self.kwargs)
            return out if self.inner.bias is None else out + self.inner.bias.detach().to(device=out.device, dtype=out.dtype)
        bias = None if self.inner.bias is None else _to_numpy(self.inner.bias)
        out = self.ctx.linear(_to_numpy(x), _to_numpy(self.inner.weight), bias, **self.kwargs)
        return torch.from_numpy(out).to(device=x.device, dtype=x.dtype)

    def extra_repr(self) -> str:
        return (f"roda, in_features={self.inner.in_features}, out_features={self.inner.out_features}, "
                f"resident={self.resident}")


def offload_linears(module: "torch.nn.Module", ctx: Context, min_weights: int = 0, **kwargs) -> int:
    """Troca, no lugar, as camadas ``nn.Linear`` de um modelo por :class:`Linear`.

    :param module: o modelo (é alterado; guarde uma cópia se quiser comparar).
    :param ctx: contexto aberto.
    :param min_weights: só troca camadas com pelo menos tantos pesos (entradas x saídas); 0 = todas.
        Camadas pequenas custam mais para enviar do que para calcular.
    :param kwargs: repassado a :class:`Linear`: ``resident`` (padrão True: os pesos ficam nos dispositivos, D-033) e as
        opções de :meth:`roda.Context.matmul` (``gpu_only``, ``only``...).
    :return: quantas camadas foram trocadas.
    """
    swapped = 0
    for name, child in list(module.named_children()):
        if isinstance(child, torch.nn.Linear):
            if child.in_features * child.out_features >= min_weights:
                setattr(module, name, Linear(ctx, child, **kwargs))
                swapped += 1
        elif not isinstance(child, Linear):
            swapped += offload_linears(child, ctx, min_weights, **kwargs)
    return swapped

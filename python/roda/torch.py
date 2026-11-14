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

Modelo residente (D-035): um ``nn.Sequential`` só de ``Linear`` e ``ReLU`` (e ``Identity``) vira um :class:`ResidentMLP`, que
sobe o MLP inteiro a cada dispositivo uma vez e deixa as ativações entre as camadas dentro dele (:func:`offload_sequentials`).

Limites: só **inferência**. O resultado sai destacado do grafo (sem gradiente): treinar com estas
camadas não atualiza os pesos. Cada chamada copia as ativações para o host e de volta. Uma alteração feita por
``weight.data`` não mexe no contador de versão: depois dela, chame :meth:`Linear.refresh`.
"""

from __future__ import annotations

import numpy as np
import torch

from . import Context

__all__ = ["matmul", "Linear", "offload_linears", "ResidentMLP", "offload_sequentials"]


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


#: Camadas que um :class:`ResidentMLP` entende (D-035): a camada densa e a ReLU que a segue; ``Identity`` não faz nada.
_MLP_TYPES = (torch.nn.Linear, torch.nn.ReLU, torch.nn.Identity)


def _mlp_spec(seq: "torch.nn.Sequential"):
    """As camadas de um ``nn.Sequential`` como ``[(Linear, "relu" | "none"), ...]``, ou ValueError se não for um MLP.

    Aceita ``Linear`` (cada uma com a ReLU que vier logo depois, se houver) e ``Identity``. Recusa qualquer outro módulo,
    uma ReLU sem ``Linear`` antes (a ReLU é parte da camada densa) e duas ReLU seguidas.
    """
    spec = []
    for i, m in enumerate(seq):
        if isinstance(m, torch.nn.Linear):
            spec.append([m, "none"])
        elif isinstance(m, torch.nn.ReLU):
            if not spec or spec[-1][1] != "none":
                raise ValueError(f"layer {i} (ReLU) does not follow a Linear that has no activation yet")
            spec[-1][1] = "relu"
        elif not isinstance(m, torch.nn.Identity):
            raise ValueError(f"layer {i} is {type(m).__name__}; a ResidentMLP takes only Linear, ReLU and Identity")
    if not spec:
        raise ValueError("a ResidentMLP needs at least one Linear")
    return [(lin, act) for lin, act in spec]


class ResidentMLP(torch.nn.Module):
    """Um ``nn.Sequential`` de ``Linear`` e ``ReLU`` que roda como **um** :class:`roda.Model` (D-035).

    O modelo sobe inteiro a cada dispositivo uma vez; a cada chamada só a entrada e a saída viajam, e as ativações entre as
    camadas ficam no dispositivo (camada densa com viés e ReLU, D-034). Os pesos continuam sendo os do ``Sequential`` original;
    o :class:`roda.Model` guarda uma **cópia**, refeita quando algum peso ou viés muda (contador de versão do PyTorch, como em
    :class:`Linear`; para escrita por ``weight.data``, :meth:`refresh`).

    A entrada pode ser de qualquer tipo de ponto flutuante: o cálculo é em ``float32`` e o resultado volta no tipo da entrada.

    :param ctx: contexto aberto (tem de continuar aberto enquanto o modelo for usado).
    :param sequential: o ``nn.Sequential``; só ``Linear``, ``ReLU`` e ``Identity``.
    :param kwargs: opções de :meth:`roda.Model.forward` (``parts``, ``gpu_only``, ``only``, ``max_attempts``).
    :raises ValueError: o módulo não é um MLP desses (veja :func:`_mlp_spec`).
    """

    def __init__(self, ctx: Context, sequential: "torch.nn.Sequential", **kwargs):
        super().__init__()
        self._spec = _mlp_spec(sequential)  # confere agora, não na primeira chamada
        self.ctx = ctx
        self.inner = sequential
        self.kwargs = kwargs
        self._model = None  # roda.Model; None antes da primeira chamada
        self._model_key = None  # o que identifica os pesos que estão em _model

    def _key(self):
        """Identifica os pesos e vieses atuais: objeto, contador de versão, endereço e forma de cada um."""
        parts = []
        for lin, act in self._spec:
            for t in (lin.weight, lin.bias):
                parts.append(None if t is None else (id(t), t._version, t.data_ptr(), tuple(t.shape)))
            parts.append(act)
        return tuple(parts)

    def _current(self) -> "roda.Model":
        """O :class:`roda.Model` com os pesos de agora: recriado (e o antigo fechado) se algum peso mudou."""
        key = self._key()
        if self._model is None or self._model_key != key or self._model.closed:
            self.refresh()
            layers = [(_to_numpy(lin.weight.t()), None if lin.bias is None else _to_numpy(lin.bias), act)
                      for lin, act in self._spec]
            self._model = self.ctx.model(layers)
            self._model_key = key
        return self._model

    @property
    def model(self):
        """O :class:`roda.Model` atual (None antes da primeira chamada ou depois de :meth:`refresh`)."""
        return self._model

    def refresh(self) -> None:
        """Descarta o modelo dos dispositivos; a próxima chamada o envia de novo. Para depois de alterar ``weight.data``."""
        if self._model is not None:
            self._model.close()
        self._model = None
        self._model_key = None

    def forward(self, x: "torch.Tensor") -> "torch.Tensor":
        out = self._current().forward(_to_numpy(x), **self.kwargs)
        return torch.from_numpy(out).to(device=x.device, dtype=x.dtype)

    def extra_repr(self) -> str:
        return f"roda, layers={len(self._spec)}, widths={[self._spec[0][0].in_features] + [l.out_features for l, _ in self._spec]}"


def offload_sequentials(module: "torch.nn.Module", ctx: Context, min_weights: int = 0, **kwargs) -> int:
    """Troca, no lugar, cada ``nn.Sequential`` que é um MLP (só ``Linear``, ``ReLU``, ``Identity``) por um :class:`ResidentMLP`.

    Um ``Sequential`` com qualquer outro módulo (``Tanh``, ``Dropout``...) fica como está e é percorrido por dentro: os
    ``Sequential`` aninhados que forem MLP são trocados. O ``module`` em si não é trocado (não há onde guardar o resultado):
    para um ``Sequential`` na raiz, crie ``ResidentMLP(ctx, modelo)`` diretamente.

    :param module: o modelo (é alterado).
    :param ctx: contexto aberto.
    :param min_weights: só troca MLPs com pelo menos tantos pesos ao todo (soma de entradas x saídas); 0 = todos.
    :param kwargs: repassado a :class:`ResidentMLP` (opções de :meth:`roda.Model.forward`).
    :return: quantos ``Sequential`` foram trocados.
    """
    swapped = 0
    for name, child in list(module.named_children()):
        if isinstance(child, (ResidentMLP, Linear)):
            continue
        spec = None
        if isinstance(child, torch.nn.Sequential):
            try:
                spec = _mlp_spec(child)
            except ValueError:
                spec = None
        if spec is not None and sum(l.in_features * l.out_features for l, _ in spec) >= min_weights:
            setattr(module, name, ResidentMLP(ctx, child, **kwargs))
            swapped += 1
        elif spec is None:
            swapped += offload_sequentials(child, ctx, min_weights, **kwargs)
    return swapped

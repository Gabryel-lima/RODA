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

Limites: só **inferência**. O resultado sai destacado do grafo (sem gradiente): treinar com estas
camadas não atualiza os pesos. Cada chamada copia os tensores para o host e de volta.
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
    :param linear: a camada original; os pesos continuam sendo os dela (não são copiados).
    :param kwargs: repassado a :meth:`roda.Context.matmul` em toda chamada.
    """

    def __init__(self, ctx: Context, linear: "torch.nn.Linear", **kwargs):
        super().__init__()
        self.ctx = ctx
        self.inner = linear
        self.kwargs = kwargs

    def forward(self, x: "torch.Tensor") -> "torch.Tensor":
        if x.dtype in _HALF:  # meia precisão: pesos no mesmo tipo (senão ValueError); o viés soma no host, no tipo do resultado
            out = matmul(self.ctx, x, self.inner.weight.t().contiguous(), **self.kwargs)
            return out if self.inner.bias is None else out + self.inner.bias.detach().to(device=out.device, dtype=out.dtype)
        bias = None if self.inner.bias is None else _to_numpy(self.inner.bias)
        out = self.ctx.linear(_to_numpy(x), _to_numpy(self.inner.weight), bias, **self.kwargs)
        return torch.from_numpy(out).to(device=x.device, dtype=x.dtype)

    def extra_repr(self) -> str:
        return f"roda, in_features={self.inner.in_features}, out_features={self.inner.out_features}"


def offload_linears(module: "torch.nn.Module", ctx: Context, min_weights: int = 0, **kwargs) -> int:
    """Troca, no lugar, as camadas ``nn.Linear`` de um modelo por :class:`Linear`.

    :param module: o modelo (é alterado; guarde uma cópia se quiser comparar).
    :param ctx: contexto aberto.
    :param min_weights: só troca camadas com pelo menos tantos pesos (entradas x saídas); 0 = todas.
        Camadas pequenas custam mais para enviar do que para calcular.
    :param kwargs: repassado a :meth:`roda.Context.matmul` (``gpu_only``, ``only``...).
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

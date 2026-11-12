"""Adaptador do PyTorch para o RODA (D-021): multiplicações de um modelo divididas entre as GPUs.

Uso típico, com um modelo pronto::

    import torch, roda, roda.torch as rt
    ctx = roda.Context(remotes=["192.168.50.125:7700"])
    model = ...                      # qualquer torch.nn.Module já treinado
    trocadas = rt.offload_linears(model, ctx, gpu_only=True)
    with torch.no_grad():
        y = model(x)                 # as camadas nn.Linear rodam nas placas do RODA
    print(ctx.last_shares)

Limites: só **inferência**. O resultado sai destacado do grafo (sem gradiente): treinar com estas
camadas não atualiza os pesos. Cada chamada copia os tensores para o host em float32 e de volta.
"""

from __future__ import annotations

import torch

from . import Context

__all__ = ["matmul", "Linear", "offload_linears"]


def _to_numpy(t: "torch.Tensor"):
    """Tensor -> array float32 no host, sem gradiente."""
    return t.detach().to(device="cpu", dtype=torch.float32).contiguous().numpy()


def matmul(ctx: Context, a: "torch.Tensor", b: "torch.Tensor", **kwargs) -> "torch.Tensor":
    """``a @ b`` calculado pelos dispositivos do RODA.

    :param ctx: contexto aberto.
    :param a: tensor ``(..., m, k)`` (ou ``(k,)``).
    :param b: tensor ``(k, n)``.
    :param kwargs: repassado a :meth:`roda.Context.matmul` (``parts``, ``gpu_only``, ``only``,
        ``max_attempts``).
    :return: tensor no dispositivo e no tipo de ``a``, sem gradiente.
    """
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

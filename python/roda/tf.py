"""Adaptador do TensorFlow/Keras para o RODA (D-021).

**Estado: só conta como testado onde o teste ``python_tf`` roda.** Sem TensorFlow instalado ele sai
como pulado (77), e este arquivo fica sem conferência; veja ``docs/hardware-matrix.md``.

Uso::

    import tensorflow as tf, roda, roda.tf as rtf
    ctx = roda.Context(remotes=["192.168.50.125:7700"])
    y = rtf.matmul(ctx, a, b)                       # tensores do TensorFlow
    camada = rtf.Dense(ctx, modelo.layers[1])       # embrulha uma keras.layers.Dense já construída

Limites: só **inferência** (o resultado vem de ``tf.numpy_function``, que não tem gradiente); float32.
"""

from __future__ import annotations

import tensorflow as tf

from . import Context

__all__ = ["matmul", "Dense"]


def matmul(ctx: Context, a, b, **kwargs):
    """``a @ b`` calculado pelos dispositivos do RODA; funciona em modo imediato e dentro de ``tf.function``.

    :param ctx: contexto aberto.
    :param a: tensor ``(..., m, k)``.
    :param b: tensor ``(k, n)``.
    :param kwargs: repassado a :meth:`roda.Context.matmul`.
    :return: tensor float32 ``(..., m, n)``.
    """
    a32, b32 = tf.cast(a, tf.float32), tf.cast(b, tf.float32)
    out = tf.numpy_function(lambda x, y: ctx.matmul(x, y, **kwargs), [a32, b32], tf.float32)
    out.set_shape(a32.shape[:-1].concatenate(b32.shape[-1:]))
    return out


class Dense(tf.keras.layers.Layer):
    """Uma ``keras.layers.Dense`` já construída cuja multiplicação roda no RODA.

    :param ctx: contexto aberto.
    :param dense: a camada original (já com pesos); viés e ativação continuam sendo os dela.
    :param kwargs: repassado a :meth:`roda.Context.matmul` em toda chamada.
    """

    def __init__(self, ctx: Context, dense, **kwargs):
        super().__init__(trainable=False)
        self.ctx = ctx
        self.inner = dense
        self.kwargs = kwargs

    def call(self, inputs):
        out = matmul(self.ctx, inputs, self.inner.kernel, **self.kwargs)
        if self.inner.use_bias:
            out = out + tf.cast(self.inner.bias, tf.float32)
        return self.inner.activation(out) if self.inner.activation is not None else out

"""Adaptador do TensorFlow/Keras para o RODA (D-021).

**Estado: só conta como testado onde o teste ``python_tf`` roda.** Sem TensorFlow instalado ele sai
como pulado (77), e este arquivo fica sem conferência; veja ``docs/hardware-matrix.md``.

Uso::

    import tensorflow as tf, roda, roda.tf as rtf
    ctx = roda.Context(remotes=["192.168.50.125:7700"])
    y = rtf.matmul(ctx, a, b)                       # tensores do TensorFlow
    camada = rtf.Dense(ctx, modelo.layers[1])       # embrulha uma keras.layers.Dense já construída

Tipos: ``float32`` (e qualquer outro, que vira float32) e, em meia precisão, ``tf.float16`` e ``tf.bfloat16`` (D-026):
os dois operandos têm de ter o mesmo tipo e **só metade dos bytes** vai aos dispositivos. O bfloat16 usa o ``ml_dtypes``,
que o TensorFlow já instala.

Limites: só **inferência** (o resultado vem de ``tf.numpy_function``, que não tem gradiente).
"""

from __future__ import annotations

import tensorflow as tf

from . import Context

__all__ = ["matmul", "Dense"]

#: Tipos de meia precisão aceitos (D-026).
_HALF = (tf.float16, tf.bfloat16)


def matmul(ctx: Context, a, b, **kwargs):
    """``a @ b`` calculado pelos dispositivos do RODA; funciona em modo imediato e dentro de ``tf.function``.

    :param ctx: contexto aberto.
    :param a: tensor ``(..., m, k)``.
    :param b: tensor ``(k, n)``; no mesmo tipo de ``a`` se este é ``float16`` ou ``bfloat16``.
    :param kwargs: repassado a :meth:`roda.Context.matmul`.
    :return: tensor ``(..., m, n)``: float32, ou do tipo de meia precisão dos operandos.
    """
    a, b = tf.convert_to_tensor(a), tf.convert_to_tensor(b)
    if a.dtype in _HALF or b.dtype in _HALF:
        if a.dtype != b.dtype:
            raise ValueError(f"roda: mixed dtypes {a.dtype.name} and {b.dtype.name}: both operands must have the same "
                             "half-precision type")
        # O NumPy entrega arrays float16 / bfloat16 (ml_dtypes) e o Context calcula no tipo deles.
        out = tf.numpy_function(lambda x, y: ctx.matmul(x, y, **kwargs), [a, b], a.dtype)
        out.set_shape(a.shape[:-1].concatenate(b.shape[-1:]))
        return out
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
        # A política de tipo da camada embrulhada: sem isso o Keras converteria a entrada de volta para float32 antes do
        # `call` (a política padrão), e o kernel em meia precisão ficaria com tipo diferente do da entrada.
        super().__init__(trainable=False, dtype=dense.dtype_policy)
        self.ctx = ctx
        self.inner = dense
        self.kwargs = kwargs

    def call(self, inputs):
        if inputs.dtype in _HALF:  # meia precisão: o kernel vai no mesmo tipo (a Dense pode guardá-lo em float32)
            out = matmul(self.ctx, inputs, tf.cast(self.inner.kernel, inputs.dtype), **self.kwargs)
            if self.inner.use_bias:
                out = out + tf.cast(self.inner.bias, out.dtype)
            return self.inner.activation(out) if self.inner.activation is not None else out
        out = matmul(self.ctx, inputs, self.inner.kernel, **self.kwargs)
        if self.inner.use_bias:
            out = out + tf.cast(self.inner.bias, tf.float32)
        return self.inner.activation(out) if self.inner.activation is not None else out

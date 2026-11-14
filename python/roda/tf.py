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

Modelo residente (D-035): uma pilha de ``Dense`` (``relu`` ou linear) vira um :class:`ResidentMLP`, que sobe o MLP inteiro a cada
dispositivo uma vez. O Keras não tem contador de versão nos pesos: a cópia só é refeita por :meth:`ResidentMLP.refresh`
(explícito, opt-in; veja a classe).

Limites: só **inferência** (o resultado vem de ``tf.numpy_function``, que não tem gradiente).
"""

from __future__ import annotations

import tensorflow as tf

from . import Context

__all__ = ["matmul", "Dense", "ResidentMLP"]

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


def _mlp_spec(layers):
    """As camadas de um ``Sequential`` (ou de uma lista) como ``[(Dense, "relu" | "none"), ...]``, ou ValueError se não for um MLP.

    Aceita ``Dense`` com ativação ``relu`` ou linear (cada uma com a ``keras.layers.ReLU`` simples que vier logo depois, se
    houver) e ``InputLayer``. Recusa qualquer outro módulo, outra ativação (``softmax``, ``tanh``...), ``ReLU`` com limite ou
    inclinação, ``ReLU`` sem ``Dense`` antes, duas ``ReLU`` seguidas e ``Dense`` ainda não construída.
    """
    spec = []
    for i, m in enumerate(getattr(layers, "layers", layers)):
        if isinstance(m, tf.keras.layers.InputLayer):
            continue
        if isinstance(m, tf.keras.layers.Dense):
            name = getattr(m.activation, "__name__", "")
            if name not in ("relu", "linear"):
                raise ValueError(f"layer {i} (Dense) has activation '{name}'; a ResidentMLP takes only relu or linear")
            if not m.built:
                raise ValueError(f"layer {i} (Dense) is not built yet: call the model once on an input first")
            spec.append([m, "relu" if name == "relu" else "none"])
        elif isinstance(m, tf.keras.layers.ReLU):
            if m.max_value is not None or float(m.negative_slope) != 0.0 or float(m.threshold) != 0.0:
                raise ValueError(f"layer {i} (ReLU) has a limit, slope or threshold; only the plain ReLU is supported")
            if not spec or spec[-1][1] != "none":
                raise ValueError(f"layer {i} (ReLU) does not follow a Dense that has no activation yet")
            spec[-1][1] = "relu"
        else:
            raise ValueError(f"layer {i} is {type(m).__name__}; a ResidentMLP takes only Dense, ReLU and InputLayer")
    if not spec:
        raise ValueError("a ResidentMLP needs at least one Dense")
    return [(d, act) for d, act in spec]


class ResidentMLP(tf.keras.layers.Layer):
    """Uma pilha de ``Dense`` (``Sequential`` ou lista de camadas já construídas) que roda como **um** :class:`roda.Model` (D-035).

    O modelo sobe inteiro a cada dispositivo uma vez; a cada chamada só a entrada e a saída viajam, e as ativações entre as
    camadas ficam no dispositivo. **Os pesos são copiados na primeira chamada e não são relidos**: o ``tf.Variable`` não
    tem contador de versão, então uma troca de pesos (treino, ``set_weights``, ``assign``) **não** é percebida. Depois
    de alterá-los, chame :meth:`refresh` (explícito de propósito: copiar e comparar os pesos a cada chamada custaria o
    que o modelo residente existe para evitar). Funciona em modo imediato e dentro de ``tf.function``.

    :param ctx: contexto aberto (tem de continuar aberto enquanto o modelo for usado).
    :param layers: o ``Sequential`` (ou a lista); só ``Dense`` com ``relu``/linear, ``ReLU`` simples e ``InputLayer``.
    :param kwargs: opções de :meth:`roda.Model.forward` (``parts``, ``gpu_only``, ``only``, ``max_attempts``).
    :raises ValueError: não é um MLP desses (veja :func:`_mlp_spec`).
    """

    def __init__(self, ctx: Context, layers, **kwargs):
        super().__init__(trainable=False, dtype="float32")
        self._spec = _mlp_spec(layers)  # confere agora, não na primeira chamada
        self.ctx = ctx
        self.inner = layers
        self.kwargs = kwargs
        self._model = None  # roda.Model; None antes da primeira chamada

    @property
    def model(self):
        """O :class:`roda.Model` atual (None antes da primeira chamada ou depois de :meth:`refresh`)."""
        return self._model

    def _current(self):
        """O :class:`roda.Model`, criado na primeira chamada com os pesos de **agora** (e não mais relidos)."""
        if self._model is None or self._model.closed:
            self._model = self.ctx.model([
                (d.kernel.numpy().astype("float32"), d.bias.numpy().astype("float32") if d.use_bias else None, act)
                for d, act in self._spec])
        return self._model

    def refresh(self) -> None:
        """Descarta o modelo dos dispositivos; a próxima chamada o recria com os pesos de agora. Chame depois de mudar os pesos."""
        if self._model is not None:
            self._model.close()
        self._model = None

    def call(self, inputs):
        x = tf.cast(inputs, tf.float32)
        out = tf.numpy_function(lambda v: self._current().forward(v, **self.kwargs), [x], tf.float32)
        out.set_shape(x.shape[:-1].concatenate([self._spec[-1][0].units]))
        return tf.cast(out, inputs.dtype) if inputs.dtype.is_floating else out

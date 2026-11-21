"""RODA em Python: multiplicação de matrizes dividida entre várias GPUs (D-021).

O módulo carrega a ``libroda.so`` (a API em C, ``include/roda/roda_c.h``) com ``ctypes`` e
trabalha com arrays do NumPy em float32. Não depende de framework de ML: os adaptadores ficam
em ``roda.torch`` e ``roda.tf``.

Exemplo::

    import numpy as np, roda
    with roda.Context() as ctx:          # servidores e chave da configuração (roda.config)
        for d in ctx.devices:
            print(d.id, d.name)
        c = ctx.matmul(a, b)             # a: (m, k), b: (k, n)  ->  (m, n)
        print(ctx.last_shares)           # quantas linhas cada placa calculou

Onde a biblioteca é procurada, em ordem: o argumento ``lib``, a variável de ambiente
``RODA_LIB`` (caminho do arquivo), ``libroda.so`` ao lado deste arquivo (o pacote instalado por
``pip``), ``build/libroda.so`` na raiz do projeto (quem usa direto do repositório) e, por fim, o
carregador do sistema (``cmake --install``).

Servidores remotos, chave e prazo vêm da configuração: argumento, ``RODA_REMOTES`` /
``RODA_KEY_FILE`` / ``RODA_TIMEOUT_MS``, ou ``~/.config/roda/config.toml`` (veja :mod:`roda.config`).
``python -m roda`` mostra a configuração em uso e os dispositivos.

Tipos: float32, float16 e bfloat16 (D-026). Em meia precisão os arrays mandam metade dos bytes
aos dispositivos; cada produto e a soma são em float32 e só o resultado é arredondado ao tipo.
O bfloat16 em arrays do NumPy precisa do pacote ``ml_dtypes`` (``Context.matmul_bits`` serve sem ele).

Limites (veja D-021): só inferência (não há gradiente); cada chamada copia os dados para os
dispositivos e de volta; a memória das placas não é somada.
"""

from __future__ import annotations

import ctypes
import os
from dataclasses import dataclass
from pathlib import Path
from typing import Iterable, Optional, Sequence, Union

import numpy as np

__all__ = ["Context", "Device", "LayeredModel", "Model", "Share", "Stage", "Tensor", "RodaError", "find_library"]

#: Tamanho dos campos de texto da API em C, em bytes (``RODA_TEXT_MAX``).
_TEXT_MAX = 128

#: Porta padrão do ``roda serve`` (``roda::kDefaultPort``).
DEFAULT_PORT = 7700


class _DeviceDesc(ctypes.Structure):
    """Espelho de ``roda_device_desc``."""

    _fields_ = [
        ("id", ctypes.c_char * _TEXT_MAX),
        ("name", ctypes.c_char * _TEXT_MAX),
        ("backend", ctypes.c_char * _TEXT_MAX),
        ("driver", ctypes.c_char * _TEXT_MAX),
        ("is_software", ctypes.c_int32),
        ("has_gemm", ctypes.c_int32),
        ("has_gemm_f16", ctypes.c_int32),
        ("has_gemm_bf16", ctypes.c_int32),
        ("memory_bytes", ctypes.c_uint64),
        ("budget_bytes", ctypes.c_uint64),
        ("has_dense", ctypes.c_int32),
    ]


class _Layer(ctypes.Structure):
    """Espelho de ``roda_layer``."""

    _fields_ = [
        ("inputs", ctypes.c_size_t),
        ("outputs", ctypes.c_size_t),
        ("weights", ctypes.c_void_p),
        ("bias", ctypes.c_void_p),
        ("activation", ctypes.c_int32),
    ]


class _LayeredOpts(ctypes.Structure):
    """Espelho de ``roda_layered_opts``."""

    _fields_ = [
        ("micro_rows", ctypes.c_uint32),
        ("gpu_only", ctypes.c_uint32),
        ("measure", ctypes.c_uint32),
        ("only_count", ctypes.c_uint32),
        ("only", ctypes.POINTER(ctypes.c_char_p)),
    ]


class _LayeredStage(ctypes.Structure):
    """Espelho de ``roda_layered_stage``."""

    _fields_ = [
        ("device", ctypes.c_char * _TEXT_MAX),
        ("first_layer", ctypes.c_size_t),
        ("layer_count", ctypes.c_size_t),
        ("resident_bytes", ctypes.c_uint64),
        ("working_bytes", ctypes.c_uint64),
    ]


#: Códigos de ``roda_activation``; os valores são do contrato e não mudam.
_ACTIVATION_CODE = {"none": 0, "relu": 1, "sigmoid": 2, "gelu": 3}


class _MatmulOpts(ctypes.Structure):
    """Espelho de ``roda_matmul_opts``."""

    _fields_ = [
        ("parts", ctypes.c_uint32),
        ("gpu_only", ctypes.c_int32),
        ("max_attempts", ctypes.c_uint32),
        ("only_count", ctypes.c_uint32),
        ("only", ctypes.POINTER(ctypes.c_char_p)),
    ]


class _Share(ctypes.Structure):
    """Espelho de ``roda_share``."""

    _fields_ = [
        ("id", ctypes.c_char * _TEXT_MAX),
        ("tasks", ctypes.c_uint64),
        ("rows", ctypes.c_uint64),
        ("busy_ms", ctypes.c_double),
    ]


@dataclass(frozen=True)
class Device:
    """Um dispositivo aberto pelo contexto."""

    id: str  #: Id para seleção: ``"vulkan:0"``, ``"remote:1"``.
    name: str  #: Nome dado pelo driver.
    backend: str  #: ``"cpu"``, ``"vulkan"`` ou ``"remote"``.
    driver: str  #: Driver e versão; vazio = desconhecido.
    is_software: bool  #: True se o cálculo roda na CPU (``cpu:0``, llvmpipe).
    has_gemm: bool  #: True se pode receber blocos de multiplicação em float32.
    memory_bytes: int  #: Memória própria, em bytes; 0 = desconhecida.
    budget_bytes: int  #: Quanto o RODA se permite usar nele, em bytes.
    has_gemm_f16: bool = False  #: True se multiplica em float16 (D-026).
    has_gemm_bf16: bool = False  #: True se multiplica em bfloat16 (D-026).
    has_dense: bool = False  #: True se calcula a camada densa inteira e pode receber blocos de :meth:`Model.forward` (D-034, D-035).


@dataclass(frozen=True)
class Share:
    """O que um dispositivo fez na última chamada."""

    id: str  #: Id do dispositivo.
    tasks: int  #: Blocos (ou matrizes do lote) que terminaram nele.
    rows: int  #: Linhas do resultado calculadas nele.
    busy_ms: float  #: Tempo somado das tarefas nele, em ms (com subir e baixar os dados).


@dataclass(frozen=True)
class Stage:
    """Um trecho de um :class:`LayeredModel`: as camadas que um dispositivo guarda."""

    device: str  #: Id do dispositivo.
    first_layer: int  #: Primeira camada do trecho.
    layer_count: int  #: Quantas camadas.
    resident_bytes: int  #: Pesos e vieses do trecho, em bytes.
    working_bytes: int  #: Ativações de um micro-lote, em bytes.


class RodaError(RuntimeError):
    """Erro devolvido pela biblioteca.

    ``status`` é o código numérico de ``roda_status`` e ``status_name`` o nome
    (``"invalid_argument"``, ``"device_lost"``...).
    """

    def __init__(self, status: int, status_name: str, message: str):
        super().__init__(f"roda: {status_name}: {message}" if message else f"roda: {status_name}")
        self.status = status
        self.status_name = status_name


def find_library(lib: Optional[Union[str, os.PathLike]] = None) -> str:
    """Devolve o caminho da ``libroda.so`` a carregar.

    :param lib: caminho explícito; None = procurar (``RODA_LIB``, depois ``libroda.so`` dentro do
        pacote, depois ``build/libroda.so`` na raiz do projeto, depois o nome ``libroda.so`` para o
        carregador do sistema).
    :return: o caminho (ou o nome simples, se só o carregador do sistema puder achar).
    :raises FileNotFoundError: se ``lib`` ou ``RODA_LIB`` apontam para um arquivo que não existe.
    """
    for source, value in (("lib", lib), ("RODA_LIB", os.environ.get("RODA_LIB"))):
        if value:
            if not Path(value).is_file():
                raise FileNotFoundError(f"roda: {source}={value!s} is not a file")
            return str(value)
    here = Path(__file__).resolve().parent
    for candidate in (here / "libroda.so", here.parents[1] / "build" / "libroda.so"):
        if candidate.is_file():
            return str(candidate)
    return "libroda.so"


def _load(lib: Optional[Union[str, os.PathLike]]) -> ctypes.CDLL:
    """Carrega a biblioteca e declara os tipos de cada função (sem isso o ctypes trunca ponteiros)."""
    path = find_library(lib)
    try:
        dll = ctypes.CDLL(path)
    except OSError as exc:
        raise OSError(
            f"roda: could not load {path} ({exc}); build it with 'make' or set RODA_LIB to libroda.so"
        ) from exc
    size_t, vp, fp = ctypes.c_size_t, ctypes.c_void_p, ctypes.POINTER(ctypes.c_float)
    opts = ctypes.POINTER(_MatmulOpts)
    dll.roda_version.restype = ctypes.c_char_p
    dll.roda_version.argtypes = []
    dll.roda_status_name.restype = ctypes.c_char_p
    dll.roda_status_name.argtypes = [ctypes.c_int]
    dll.roda_create.restype = vp
    dll.roda_create.argtypes = []
    dll.roda_set_reconnect.restype = ctypes.c_int
    dll.roda_set_reconnect.argtypes = [vp, ctypes.c_int]
    dll.roda_set_policy.restype = ctypes.c_int
    dll.roda_set_policy.argtypes = [vp, ctypes.c_int]
    dll.roda_policy_get.restype = ctypes.c_int
    dll.roda_policy_get.argtypes = [vp]
    dll.roda_add_remote.restype = ctypes.c_int
    dll.roda_add_remote.argtypes = [vp, ctypes.c_char_p, ctypes.c_uint16, ctypes.c_char_p, ctypes.c_int]
    dll.roda_start.restype = ctypes.c_int
    dll.roda_start.argtypes = [vp]
    dll.roda_device_count.restype = size_t
    dll.roda_device_count.argtypes = [vp]
    dll.roda_device_get.restype = ctypes.c_int
    dll.roda_device_get.argtypes = [vp, size_t, ctypes.POINTER(_DeviceDesc)]
    dll.roda_matmul.restype = ctypes.c_int
    dll.roda_matmul.argtypes = [vp, size_t, size_t, size_t, fp, fp, fp, opts]
    dll.roda_matmul_t.restype = ctypes.c_int
    dll.roda_matmul_t.argtypes = [vp, ctypes.c_int, size_t, size_t, size_t, vp, vp, vp, opts]
    dll.roda_bmm_t.restype = ctypes.c_int
    dll.roda_bmm_t.argtypes = [vp, ctypes.c_int, size_t, size_t, size_t, size_t, vp, vp, vp, opts]
    dll.roda_bmm.restype = ctypes.c_int
    dll.roda_bmm.argtypes = [vp, size_t, size_t, size_t, size_t, fp, fp, fp, opts]
    dll.roda_tensor_create_view.restype = vp
    dll.roda_tensor_create_view.argtypes = [vp, ctypes.c_int, size_t, size_t, vp]
    dll.roda_tensor_create.restype = vp
    dll.roda_tensor_create.argtypes = [vp, ctypes.c_int, size_t, size_t, vp]
    dll.roda_matmul_resident.restype = ctypes.c_int
    dll.roda_matmul_resident.argtypes = [vp, size_t, vp, vp, vp, opts]
    dll.roda_tensor_uploads.restype = ctypes.c_uint64
    dll.roda_tensor_uploads.argtypes = [vp]
    dll.roda_tensor_destroy.restype = None
    dll.roda_tensor_destroy.argtypes = [vp]
    dll.roda_model_create.restype = vp
    dll.roda_model_create.argtypes = [vp, ctypes.POINTER(_Layer), size_t]
    dll.roda_model_forward.restype = ctypes.c_int
    dll.roda_model_forward.argtypes = [vp, vp, size_t, fp, fp, opts]
    dll.roda_model_uploads.restype = ctypes.c_uint64
    dll.roda_model_uploads.argtypes = [vp]
    dll.roda_model_destroy.restype = None
    dll.roda_model_destroy.argtypes = [vp]
    dll.roda_layered_create.restype = vp
    dll.roda_layered_create.argtypes = [vp, ctypes.POINTER(_Layer), size_t, ctypes.POINTER(_LayeredOpts)]
    dll.roda_layered_forward.restype = ctypes.c_int
    dll.roda_layered_forward.argtypes = [vp, vp, size_t, fp, fp, ctypes.c_uint32]
    dll.roda_layered_stage_count.restype = size_t
    dll.roda_layered_stage_count.argtypes = [vp]
    dll.roda_layered_stage_info.restype = ctypes.c_int
    dll.roda_layered_stage_info.argtypes = [vp, size_t, ctypes.POINTER(_LayeredStage)]
    dll.roda_layered_uploads.restype = ctypes.c_uint64
    dll.roda_layered_uploads.argtypes = [vp]
    dll.roda_layered_replacements.restype = ctypes.c_uint64
    dll.roda_layered_replacements.argtypes = [vp]
    dll.roda_layered_readmit.restype = ctypes.c_int
    dll.roda_layered_readmit.argtypes = [vp, vp, ctypes.POINTER(size_t)]
    dll.roda_layered_set_readmit_interval_ms.restype = ctypes.c_int
    dll.roda_layered_set_readmit_interval_ms.argtypes = [vp, ctypes.c_uint64]
    dll.roda_layered_readmit_interval_ms.restype = ctypes.c_uint64
    dll.roda_layered_readmit_interval_ms.argtypes = [vp]
    dll.roda_layered_resumed_rows.restype = ctypes.c_uint64
    dll.roda_layered_resumed_rows.argtypes = [vp]
    dll.roda_layered_set_readmit_every.restype = ctypes.c_int
    dll.roda_layered_set_readmit_every.argtypes = [vp, ctypes.c_uint64]
    dll.roda_layered_readmit_every.restype = ctypes.c_uint64
    dll.roda_layered_readmit_every.argtypes = [vp]
    dll.roda_layered_destroy.restype = None
    dll.roda_layered_destroy.argtypes = [vp]
    dll.roda_last_share_count.restype = size_t
    dll.roda_last_share_count.argtypes = [vp]
    dll.roda_last_share.restype = ctypes.c_int
    dll.roda_last_share.argtypes = [vp, size_t, ctypes.POINTER(_Share)]
    dll.roda_last_error.restype = ctypes.c_char_p
    dll.roda_last_error.argtypes = [vp]
    dll.roda_destroy.restype = None
    dll.roda_destroy.argtypes = [vp]
    return dll


#: Política da fila compartilhada: nome em Python -> valor de ``roda_policy`` (``roda_c.h``).
_POLICIES = {"pull": 0, "cost_aware": 1}


def _parse_remote(remote: Union[str, Sequence]) -> tuple[str, int]:
    """Aceita ``"host:porta"``, ``"host"`` (porta 7700) ou ``(host, porta)``."""
    if isinstance(remote, str):
        host, sep, port = remote.rpartition(":")
        if not sep:
            return remote, DEFAULT_PORT
        if not host or not port.isdigit() or not 1 <= int(port) <= 65535:
            raise ValueError(f"roda: remote must be 'host:port' with port 1-65535, got {remote!r}")
        return host, int(port)
    host, port = remote
    if not isinstance(host, str) or not host or not 1 <= int(port) <= 65535:
        raise ValueError(f"roda: remote must be (host, port) with port 1-65535, got {remote!r}")
    return host, int(port)


#: Código de cada tipo na API em C (``roda_dtype``; os valores de ``roda::DType``) e os de meia precisão (D-026).
_DTYPE_CODE = {"float32": 0, "float16": 1, "bfloat16": 2}
_HALF = ("float16", "bfloat16")
_DTYPE_ALIASES = {"f32": "float32", "fp32": "float32", "f16": "float16", "fp16": "float16", "half": "float16",
                  "bf16": "bfloat16"}


def _ml_dtypes():
    """O módulo ``ml_dtypes`` (traz o ``bfloat16`` ao NumPy; o TensorFlow já o instala) ou um erro que diz o que fazer."""
    try:
        import ml_dtypes
    except ImportError:
        raise ImportError(
            "roda: bfloat16 numpy arrays need the 'ml_dtypes' package (pip install ml_dtypes); without it, "
            "pass the raw 16 bits to Context.matmul_bits(..., dtype='bfloat16')"
        ) from None
    return ml_dtypes


def _dtype_name(dtype) -> str:
    """Nome canônico (``float32``, ``float16`` ou ``bfloat16``) de um tipo dado como texto ou como ``np.dtype``."""
    name = dtype if isinstance(dtype, str) else np.dtype(dtype).name
    name = _DTYPE_ALIASES.get(name, name)
    if name not in _DTYPE_CODE:
        raise ValueError(f"roda: unsupported dtype {dtype!r}; use one of {sorted(_DTYPE_CODE)}")
    return name


def _resolve_dtype(a, b, dtype) -> str:
    """O tipo do cálculo: o pedido, ou o dos arrays (os dois em meia precisão iguais), ou ``float32``."""
    if dtype is not None:
        return _dtype_name(dtype)
    da, db = np.asarray(a).dtype.name, np.asarray(b).dtype.name
    if da in _HALF or db in _HALF:
        if da != db:
            raise ValueError(f"roda: mixed dtypes {da} and {db}: a and b must have the same half-precision type "
                             "(or pass dtype= to convert both)")
        return da
    return "float32"


def _prepare(x, kind: str, name: str) -> np.ndarray:
    """Array contíguo para o núcleo: ``float32``, ou os bits (``uint16``) de ``float16``/``bfloat16``."""
    if kind == "float32":
        arr = np.ascontiguousarray(x, dtype=np.float32)
    elif kind == "float16":
        arr = np.ascontiguousarray(x, dtype=np.float16).view(np.uint16)
    else:
        arr = np.ascontiguousarray(x, dtype=_ml_dtypes().bfloat16).view(np.uint16)
    if arr.size == 0:
        raise ValueError(f"roda: {name} is empty (shape {arr.shape})")
    return arr


def _finish(arr: np.ndarray, kind: str) -> np.ndarray:
    """Devolve o resultado do núcleo no tipo do cálculo (os bits ``uint16`` voltam a ser ``float16``/``bfloat16``)."""
    if kind == "float32":
        return arr
    return arr.view(np.float16) if kind == "float16" else arr.view(_ml_dtypes().bfloat16)


class Tensor:
    """Matriz residente (D-033): os pesos de uma camada, enviados a cada dispositivo uma vez e guardados lá.

    Crie com :meth:`Context.tensor` e passe como ``b`` a :meth:`Context.matmul`. Os dados são **copiados** na criação:
    alterar o array original depois não muda o tensor (pesos novos pedem um tensor novo). Cada dispositivo o recebe na
    primeira conta que faz com ele e o guarda até :meth:`close` (ou até o contexto fechar); isso ocupa a memória do
    dispositivo enquanto o tensor viver.
    """

    def __init__(self, ctx: "Context", handle, shape: tuple, kind: str, keep=None):
        self._ctx = ctx
        self._handle = handle
        self._keep = keep  # o array emprestado (``borrow=True``) fica vivo enquanto o tensor viver
        self.shape = shape  #: ``(k, n)``.
        self.dtype = kind  #: ``"float32"``, ``"float16"`` ou ``"bfloat16"``.

    @property
    def uploads(self) -> int:
        """Quantas vezes os dados foram enviados a um dispositivo: um por dispositivo que já o usou. 0 depois de fechado."""
        if not self._handle:
            return 0
        return int(self._ctx._dll.roda_tensor_uploads(self._handle))

    @property
    def closed(self) -> bool:
        """True depois de :meth:`close`, ou depois que o contexto dele fechou."""
        return not self._handle or not self._ctx._ctx

    def close(self) -> None:
        """Tira o tensor dos dispositivos e libera a cópia no host. Pode ser chamado mais de uma vez."""
        if getattr(self, "_handle", None):
            self._ctx._dll.roda_tensor_destroy(self._handle)
            self._handle = None
            self._keep = None

    def __enter__(self) -> "Tensor":
        return self

    def __exit__(self, *exc) -> None:
        self.close()

    def __del__(self):
        try:
            self.close()
        except Exception:  # o interpretador pode estar terminando
            pass

    def __repr__(self) -> str:
        state = "closed" if self.closed else f"uploads={self.uploads}"
        return f"<roda.Tensor {self.shape[0]}x{self.shape[1]} {self.dtype} {state}>"


class Model:
    """Modelo residente (D-035): um MLP que sobe inteiro a cada dispositivo uma vez e fica lá.

    Crie com :meth:`Context.model`. A cada :meth:`forward`, o lote é cortado em blocos de linhas; cada bloco sobe só a sua
    parte da entrada, atravessa **todas** as camadas dentro do dispositivo (camada densa com viés e ReLU, D-034) e desce só
    a sua parte da saída. As camadas são **copiadas** na criação: alterar os arrays originais depois não muda o modelo
    (pesos novos pedem um modelo novo). Ocupa a memória de cada dispositivo que o usou até :meth:`close`.
    """

    def __init__(self, ctx: "Context", handle, widths: tuple):
        self._ctx = ctx
        self._handle = handle
        self.widths = widths  #: Larguras, da entrada à saída: ``(entradas, ..., saídas)``.

    @property
    def input_width(self) -> int:
        """Largura da entrada (a da primeira camada)."""
        return self.widths[0]

    @property
    def output_width(self) -> int:
        """Largura da saída (a da última camada)."""
        return self.widths[-1]

    @property
    def uploads(self) -> int:
        """Quantas vezes o modelo inteiro foi enviado a um dispositivo: um por dispositivo que já o usou. 0 depois de fechado."""
        if not self._handle:
            return 0
        return int(self._ctx._dll.roda_model_uploads(self._handle))

    @property
    def closed(self) -> bool:
        """True depois de :meth:`close`, ou depois que o contexto dele fechou."""
        return not self._handle or not self._ctx._ctx

    def forward(self, x, *, parts: int = 0, gpu_only: bool = False, only: Optional[Sequence[str]] = None,
                max_attempts: int = 0) -> np.ndarray:
        """Passa ``x`` pelo modelo inteiro, dividindo o lote entre os dispositivos que anunciam a camada densa.

        :param x: array ``(..., entradas)``; as dimensões da frente são o lote. Um vetor ``(entradas,)`` vale ``(1, entradas)``.
            Qualquer tipo numérico vira ``float32``.
        :param parts: blocos de linhas; 0 = automático. :param gpu_only: True exclui a CPU e os drivers por software.
        :param only: ids dos dispositivos que podem trabalhar; None = todos os que anunciam a camada densa.
        :param max_attempts: tentativas por bloco, 1 a 16; 0 = padrão (2).
        :return: array ``float32`` ``(..., saídas)`` (ou ``(saídas,)`` se ``x`` era um vetor).
        :raises ValueError: modelo fechado, de outro contexto, ou ``x`` com a largura errada.
        :raises RodaError: erro da biblioteca (nenhum dispositivo com a camada densa, memória, dispositivo perdido...).
        """
        return self._ctx._model_forward(self, x, parts, gpu_only, only, max_attempts)

    __call__ = forward

    def close(self) -> None:
        """Tira o modelo dos dispositivos e libera a cópia no host. Pode ser chamado mais de uma vez."""
        if getattr(self, "_handle", None):
            self._ctx._dll.roda_model_destroy(self._handle)
            self._handle = None

    def __enter__(self) -> "Model":
        return self

    def __exit__(self, *exc) -> None:
        self.close()

    def __del__(self):
        try:
            self.close()
        except Exception:  # o interpretador pode estar terminando
            pass

    def __repr__(self) -> str:
        state = "closed" if self.closed else f"uploads={self.uploads}"
        return f"<roda.Model {'-'.join(str(w) for w in self.widths)} {state}>"


class LayeredModel:
    """Modelo cortado por camadas (D-045, D-046): um MLP que **não cabe num dispositivo** mora em vários.

    Crie com :meth:`Context.layered_model`. Cada dispositivo guarda **só um trecho** de camadas (:attr:`stages`), de modo que a **soma**
    das memórias é que conta, e cada lote atravessa os dispositivos em pipeline de micro-lotes. Diferente de :class:`Model`, em que cada
    dispositivo guarda o modelo inteiro. As camadas são **copiadas** na criação.

    Se um dispositivo cai no meio de um :meth:`forward`, o corte é **refeito** com os que sobraram e o lote recomeça: um dispositivo
    recuperável (``Context(reconnect_s=...)``) que volta fica e recebe os pesos de novo; um que não volta é excluído **deste modelo** para
    sempre (:attr:`replacements` conta). Se o que sobrou não comporta o modelo, o :meth:`forward` levanta :class:`RodaError` ``device_lost``.
    Só float32 e camadas densas; não use ao mesmo tempo que outra conta do mesmo contexto em outra thread.
    """

    def __init__(self, ctx: "Context", handle, widths: tuple):
        self._ctx = ctx
        self._handle = handle
        self.widths = widths  #: Larguras, da entrada à saída: ``(entradas, ..., saídas)``.

    @property
    def input_width(self) -> int:
        """Largura da entrada (a da primeira camada)."""
        return self.widths[0]

    @property
    def output_width(self) -> int:
        """Largura da saída (a da última camada)."""
        return self.widths[-1]

    @property
    def closed(self) -> bool:
        """True depois de :meth:`close`, ou depois que o contexto dele fechou."""
        return not self._handle or not self._ctx._ctx

    @property
    def stages(self) -> list:
        """Onde ficou cada trecho agora, em ordem de camada (lista de :class:`Stage`); muda depois de uma queda. Vazia depois de fechado."""
        if self.closed:
            return []
        out = []
        for i in range(int(self._ctx._dll.roda_layered_stage_count(self._handle))):
            st = _LayeredStage()
            self._ctx._check(self._ctx._dll.roda_layered_stage_info(self._handle, i, ctypes.byref(st)))
            out.append(Stage(st.device.decode(), int(st.first_layer), int(st.layer_count), int(st.resident_bytes), int(st.working_bytes)))
        return out

    @property
    def uploads(self) -> int:
        """Envios completos de um trecho a um dispositivo desde a criação. 0 depois de fechado."""
        return 0 if self.closed else int(self._ctx._dll.roda_layered_uploads(self._handle))

    @property
    def replacements(self) -> int:
        """Quantas vezes o corte foi refeito (ou um dispositivo recuperado) depois de uma queda. 0 depois de fechado."""
        return 0 if self.closed else int(self._ctx._dll.roda_layered_replacements(self._handle))

    def forward(self, x, *, micro_batches: int = 0) -> np.ndarray:
        """Passa ``x`` pelo modelo: cada dispositivo calcula o seu trecho, em pipeline.

        :param x: array ``(..., entradas)``; as dimensões da frente são o lote. Um vetor ``(entradas,)`` vale ``(1, entradas)``. Qualquer tipo numérico vira ``float32``.
        :param micro_batches: em quantos micro-lotes cortar o lote; 0 = automático (nunca menos que ``ceil(linhas / micro_rows)``).
        :return: array ``float32`` ``(..., saídas)`` (ou ``(saídas,)`` se ``x`` era um vetor).
        :raises ValueError: modelo fechado, ``x`` com a largura errada ou ``micro_batches`` fora de 0 a 2**32-1.
        :raises RodaError: erro da biblioteca (``device_lost`` se um dispositivo caiu e o resto não comporta o modelo, memória, driver...).
        """
        return self._ctx._layered_forward(self, x, micro_batches)

    __call__ = forward

    @property
    def resumed_rows(self) -> int:
        """Linhas que uma queda no meio de um :meth:`forward` não obrigou a refazer desde a criação (D-072): as que já tinham passado por todos os estágios
        ficam e só o resto roda no corte novo. 0 depois de fechado."""
        return 0 if self.closed else int(self._ctx._dll.roda_layered_resumed_rows(self._handle))

    @property
    def readmit_interval_ms(self) -> int:
        """Readmissão por tempo (D-075): N > 0 = no começo de um :meth:`forward`, se já passaram ao menos N milissegundos desde a última tentativa (ou desde a criação, ou
        desde esta atribuição), o modelo faz o que :meth:`readmit` faz (pode esperar a reconexão do excluído); 0 = nunca (o padrão). Atribuível; vale a partir do próximo ``forward``. 0 depois de fechado."""
        return 0 if self.closed else int(self._ctx._dll.roda_layered_readmit_interval_ms(self._handle))

    @readmit_interval_ms.setter
    def readmit_interval_ms(self, value: int) -> None:
        if self.closed:
            raise ValueError("roda: the layered model is closed")
        if not 0 <= int(value) <= 0xFFFFFFFFFFFFFFFF:
            raise ValueError("roda: readmit_interval_ms must be 0 to 2**64-1")
        self._ctx._check(self._ctx._dll.roda_layered_set_readmit_interval_ms(self._handle, int(value)))

    @property
    def readmit_every(self) -> int:
        """Readmissão automática (D-073): N > 0 = no começo de todo N-ésimo :meth:`forward` o modelo faz o que :meth:`readmit` faz (pode esperar a reconexão
        do excluído; um erro do corte novo é ignorado); 0 = nunca (o padrão). Pode ser atribuído; vale a partir do próximo ``forward``. 0 depois de fechado."""
        return 0 if self.closed else int(self._ctx._dll.roda_layered_readmit_every(self._handle))

    @readmit_every.setter
    def readmit_every(self, value: int) -> None:
        if self.closed:
            raise ValueError("roda: the layered model is closed")
        if not 0 <= int(value) <= 0xFFFFFFFFFFFFFFFF:
            raise ValueError("roda: readmit_every must be 0 to 2**64-1")
        self._ctx._check(self._ctx._dll.roda_layered_set_readmit_every(self._handle, int(value)))

    def readmit(self) -> int:
        """Tenta trazer de volta os dispositivos que uma queda excluiu deste modelo (D-067).

        Chama a recuperação de cada excluído que a declara (``Context(reconnect_s=...)``) e, se algum voltou, refaz o corte com ele;
        os pesos sobem no próximo :meth:`forward` e :attr:`replacements` sobe uma vez. Pode esperar a reconexão.

        :return: quantos dispositivos voltaram (0 = nada mudou: sem excluídos, ou nenhum respondeu).
        :raises ValueError: modelo fechado.
        :raises RodaError: erro do corte novo (o corte antigo continua valendo).
        """
        if self.closed:
            raise ValueError("roda: the layered model is closed")
        return self._ctx._layered_readmit(self)

    def close(self) -> None:
        """Tira o modelo dos dispositivos e libera a cópia no host. Pode ser chamado mais de uma vez."""
        if getattr(self, "_handle", None):
            self._ctx._dll.roda_layered_destroy(self._handle)
            self._handle = None

    def __enter__(self) -> "LayeredModel":
        return self

    def __exit__(self, *exc) -> None:
        self.close()

    def __del__(self):
        try:
            self.close()
        except Exception:  # o interpretador pode estar terminando
            pass

    def __repr__(self) -> str:
        state = "closed" if self.closed else f"stages={len(self.stages)} uploads={self.uploads}"
        return f"<roda.LayeredModel {'-'.join(str(w) for w in self.widths)} {state}>"


class Context:
    """Os dispositivos desta máquina mais os de servidores ``roda serve``, prontos para calcular.

    :param remotes: servidores a acrescentar: ``"host:porta"``, ``"host"`` (porta 7700) ou
        ``(host, porta)``. Os dispositivos deles aparecem como ``remote:N`` (o segundo servidor,
        ``remote1:N``). Um servidor fora do ar não é erro: ele só não contribui com dispositivos.
        None = da configuração (:mod:`roda.config`); ``[]`` = nenhum, ignorando a configuração.
    :param key_file: chave compartilhada (``roda keygen``); só é lida se houver servidores.
        None = da configuração (padrão ``roda.key`` na pasta atual).
    :param timeout_ms: prazo de cada pedido a um servidor, 500 a 600000 ms; 0 = padrão (30000).
        None = da configuração.
    :param lib: caminho da ``libroda.so``; None = procurar (veja :func:`find_library`).
    :param reconnect_s: segundos que um servidor tenta reconectar depois de uma queda (0 a 3600; 0 = nunca, o cabo). Com janela, o dispositivo caído
        fica suspenso e as chamadas esperam por ele; voltando, tensores e modelos que viviam só no servidor **se perderam** (``RodaError`` ``DEVICE_LOST`` ao usá-los).
    :param policy: política da fila compartilhada: ``"pull"`` (padrão: o dispositivo livre puxa o próximo bloco) ou ``"cost_aware"`` (na cauda, o dispositivo
        lento deixa o bloco para um mais rápido que terminaria antes; usa a média dos blocos já feitos, e sem média puxa). Não muda o resultado das contas,
        só quem calcula cada bloco; se compensa depende dos seus dispositivos (meça). Outro valor levanta ``ValueError``.
    :raises RodaError: se a chave não pôde ser lida ou nenhum dispositivo abriu.
    :raises ValueError: configuração inválida (argumento, ambiente ou arquivo) ou ``policy`` desconhecida.

    Um contexto atende uma chamada de cada vez. Feche com :meth:`close` ou use ``with``.
    """

    def __init__(
        self,
        remotes: Optional[Iterable[Union[str, Sequence]]] = None,
        key_file: Optional[Union[str, os.PathLike]] = None,
        timeout_ms: Optional[int] = None,
        lib: Optional[Union[str, os.PathLike]] = None,
        reconnect_s: int = 0,
        policy: str = "pull",
    ):
        from . import config  # aqui, e não no topo: roda.config não depende da biblioteca

        self.settings = config.load(None if remotes is None else list(remotes), key_file, timeout_ms)  #: Configuração em uso.
        remotes, key_file, timeout_ms = self.settings.remotes, self.settings.key_file, self.settings.timeout_ms
        if policy not in _POLICIES:
            raise ValueError(f"roda: policy must be one of {sorted(_POLICIES)}, got {policy!r}")
        self._dll = _load(lib)
        self._ctx = self._dll.roda_create()
        if not self._ctx:
            raise MemoryError("roda: roda_create failed")
        self.last_shares: list[Share] = []  #: Quem fez o quê na última chamada bem-sucedida.
        try:
            self._check(self._dll.roda_set_reconnect(self._ctx, int(reconnect_s)))
            self._check(self._dll.roda_set_policy(self._ctx, _POLICIES[policy]))
            for remote in remotes:
                host, port = _parse_remote(remote)
                self._check(
                    self._dll.roda_add_remote(
                        self._ctx, host.encode(), port, os.fsencode(key_file), int(timeout_ms)
                    )
                )
            self._check(self._dll.roda_start(self._ctx))
        except BaseException:
            self.close()
            raise
        self.devices: list[Device] = self._read_devices()  #: Dispositivos abertos, na ordem do registro.

    @property
    def policy(self) -> str:
        """Política da fila compartilhada em uso: ``"pull"`` ou ``"cost_aware"`` (a do runtime, lida da biblioteca)."""
        if not self._ctx:
            raise ValueError("roda: the context is closed")
        value = self._dll.roda_policy_get(self._ctx)
        for name, v in _POLICIES.items():
            if v == value:
                return name
        raise RodaError(9, "internal", f"unknown policy value {value} from the library")

    # ---- ciclo de vida ----

    def close(self) -> None:
        """Para o runtime e fecha dispositivos e conexões. Pode ser chamado mais de uma vez."""
        if getattr(self, "_ctx", None):
            self._dll.roda_destroy(self._ctx)
            self._ctx = None

    def __enter__(self) -> "Context":
        return self

    def __exit__(self, *exc) -> None:
        self.close()

    def __del__(self):
        try:
            self.close()
        except Exception:  # o interpretador pode estar terminando
            pass

    @property
    def version(self) -> str:
        """Versão da biblioteca carregada."""
        return self._dll.roda_version().decode()

    # ---- contas ----

    def matmul(self, a, b, *, dtype=None, parts: int = 0, gpu_only: bool = False,
               only: Optional[Sequence[str]] = None, max_attempts: int = 0) -> np.ndarray:
        """Calcula ``a @ b`` dividindo blocos de linhas entre os dispositivos.

        :param a: array ``(..., m, k)``; as dimensões da frente são tratadas como mais linhas
            (é o caso de um lote passando por uma camada densa). Um vetor ``(k,)`` vale ``(1, k)``.
        :param b: matriz ``(k, n)``, ou um :class:`Tensor` de :meth:`tensor` (os pesos ficam nos dispositivos entre
            chamadas, D-033; o tipo do cálculo é então o do tensor).
        :param dtype: tipo do cálculo: ``"float32"``, ``"float16"`` ou ``"bfloat16"`` (também ``np.float16`` etc.).
            None = o dos arrays: se ``a`` e ``b`` são ``float16`` (ou os dois ``bfloat16``), o cálculo é em meia
            precisão e manda **metade dos bytes** aos dispositivos; qualquer outro tipo vira ``float32``. Um só
            em meia precisão e o outro não é erro (``ValueError``). ``bfloat16`` precisa do pacote ``ml_dtypes``
            (o TensorFlow já o instala); sem ele, use :meth:`matmul_bits`.
        :param parts: blocos de linhas; 0 = automático (um só para matrizes pequenas, senão 4 por
            dispositivo, e sempre o bastante para respeitar o limite de 2^30 multiplicações por bloco).
        :param gpu_only: True exclui a CPU e os drivers por software.
        :param only: ids dos dispositivos que podem trabalhar; None = todos os que anunciam o tipo.
        :param max_attempts: tentativas por bloco, 1 a 16; 0 = padrão (2). Um bloco cujo dispositivo
            cai é refeito em outro.
        :return: array ``(..., m, n)`` no tipo do cálculo (ou ``(n,)`` se ``a`` era um vetor). Em meia precisão,
            cada produto e a soma são em float32 e só o resultado é arredondado (ao mais próximo, empate no par).
        :raises ValueError: formas ou tipos incompatíveis.
        :raises RodaError: erro da biblioteca (sem dispositivo elegível para o tipo, memória, dispositivo perdido...).
        """
        if isinstance(b, Tensor):
            kind = self._tensor_kind(b, dtype)
            da = np.asarray(a).dtype.name
            # Meia precisão de um lado só é erro, como entre dois arrays; `dtype=` (igual ao do tensor) pede a conversão de `a`.
            if da != kind and (da in _HALF or (kind in _HALF and dtype is None)):
                raise ValueError(f"roda: mixed dtypes: a is {da} and the tensor is {kind} "
                                 "(convert a, or pass dtype= equal to the tensor's)")
            return _finish(self._matmul_tensor(_prepare(a, kind, "a"), b, parts, gpu_only, only, max_attempts), kind)
        kind = _resolve_dtype(a, b, dtype)
        out = self._matmul_raw(_prepare(a, kind, "a"), _prepare(b, kind, "b"), kind, parts, gpu_only, only, max_attempts)
        return _finish(out, kind)

    def tensor(self, b, *, dtype=None, borrow: bool = False) -> Tensor:
        """Cria uma matriz residente (D-033) para usar como ``b`` em :meth:`matmul`: os pesos sobem a cada dispositivo
        uma vez, na primeira conta que ele faz com ela, em vez de a cada chamada.

        :param b: matriz ``(k, n)``. Os dados são **copiados**: alterar ``b`` depois não muda o tensor (com ``borrow=True``, veja abaixo).
        :param dtype: ``"float32"``, ``"float16"`` ou ``"bfloat16"``; None = o do array (meia precisão se ``b`` está
            em meia precisão, senão ``float32``).
        :param borrow: True **não copia** (D-071): o tensor usa a memória do próprio array ``b``, que o tensor mantém vivo, para pesos de vários GB
            não ocuparem a RAM duas vezes. ``b`` tem de já ser um array NumPy C-contíguo do tipo do tensor (``float32``, ou ``float16``/``bfloat16``) e **não pode
            ser alterado** enquanto o tensor viver: mudar ``b`` antes da primeira conta muda o tensor; depois dela, o que já subiu a um dispositivo não muda.
        :return: o :class:`Tensor`. Feche com :meth:`Tensor.close` (ou ``with``) para devolver a memória dos dispositivos;
            fechar o contexto também o invalida.
        :raises ValueError: ``b`` não é 2-D, está vazio ou o tipo não é aceito; com ``borrow=True``, ``b`` que exigiria conversão ou cópia.
        :raises RodaError: erro da biblioteca (falta de memória no host).
        """
        if dtype is not None:
            kind = _dtype_name(dtype)
        else:
            name = np.asarray(b).dtype.name
            kind = name if name in _HALF else "float32"
        arr = _prepare(b, kind, "b")
        if borrow:
            if not isinstance(b, np.ndarray) or not np.shares_memory(arr, b):
                raise ValueError("roda: borrow=True needs a C-contiguous numpy array already in the tensor's dtype (no conversion or copy)")
            return self._make_tensor(arr, kind, borrow=True)
        return self._make_tensor(arr, kind)

    def tensor_bits(self, b_bits, dtype) -> Tensor:
        """Como :meth:`tensor` em meia precisão, com os **bits** dos elementos (para quem não tem ``ml_dtypes``).

        :param b_bits: array ``uint16`` ``(k, n)`` com os bits de ``float16`` ou ``bfloat16``.
        :param dtype: ``"float16"`` ou ``"bfloat16"``.
        :return: o :class:`Tensor`; use-o com :meth:`matmul_bits`.
        :raises ValueError: tipo que não é de meia precisão, ou array que não é ``uint16``.
        """
        kind = _dtype_name(dtype)
        if kind not in _HALF:
            raise ValueError(f"roda: tensor_bits needs dtype 'float16' or 'bfloat16', got {dtype!r}")
        if not isinstance(b_bits, np.ndarray) or b_bits.dtype != np.uint16 or b_bits.size == 0:
            raise ValueError("roda: b_bits must be a non-empty numpy uint16 array")
        return self._make_tensor(np.ascontiguousarray(b_bits), kind)

    def matmul_bits(self, a_bits, b_bits, dtype, *, parts: int = 0, gpu_only: bool = False,
                    only: Optional[Sequence[str]] = None, max_attempts: int = 0) -> np.ndarray:
        """Como :meth:`matmul` em meia precisão, com os **bits** dos elementos (para quem não tem ``ml_dtypes``).

        :param a_bits: array ``uint16`` ``(..., m, k)`` com os bits de ``float16`` ou ``bfloat16``.
        :param b_bits: array ``uint16`` ``(k, n)``.
        :param dtype: ``"float16"`` ou ``"bfloat16"``.
        :param parts: veja :meth:`matmul`. :param gpu_only: idem. :param only: idem. :param max_attempts: idem.
        :return: array ``uint16`` ``(..., m, n)`` com os bits do resultado.
        :raises ValueError: tipo que não é de meia precisão, ou arrays que não são ``uint16``.
        """
        kind = _dtype_name(dtype)
        if kind not in _HALF:
            raise ValueError(f"roda: matmul_bits needs dtype 'float16' or 'bfloat16', got {dtype!r}")
        if isinstance(b_bits, Tensor):  # tensor residente em meia precisão: só `a` vem em bits
            if self._tensor_kind(b_bits, kind) != kind:  # pragma: no cover - _tensor_kind já recusa
                raise ValueError("roda: dtype does not match the tensor")
            if not isinstance(a_bits, np.ndarray) or a_bits.dtype != np.uint16 or a_bits.size == 0:
                raise ValueError("roda: a_bits must be a non-empty numpy uint16 array")
            return self._matmul_tensor(np.ascontiguousarray(a_bits), b_bits, parts, gpu_only, only, max_attempts)
        for name, x in (("a_bits", a_bits), ("b_bits", b_bits)):
            if not isinstance(x, np.ndarray) or x.dtype != np.uint16 or x.size == 0:
                raise ValueError(f"roda: {name} must be a non-empty numpy uint16 array")
        return self._matmul_raw(np.ascontiguousarray(a_bits), np.ascontiguousarray(b_bits), kind, parts, gpu_only, only,
                                max_attempts)

    def bmm(self, a, b, *, dtype=None, gpu_only: bool = False, only: Optional[Sequence[str]] = None,
            max_attempts: int = 0) -> np.ndarray:
        """Calcula um lote de multiplicações independentes, uma tarefa por matriz.

        :param a: array ``(lote, m, k)``.
        :param b: array ``(lote, k, n)``; ``m*n*k`` de cada par até 2^30, lote até 4096.
        :param dtype: como em :meth:`matmul` (None = o dos arrays).
        :param gpu_only: True exclui a CPU e os drivers por software.
        :param only: ids dos dispositivos que podem trabalhar; None = todos os que anunciam o tipo.
        :param max_attempts: tentativas por matriz, 1 a 16; 0 = padrão (2).
        :return: array ``(lote, m, n)`` no tipo do cálculo.
        :raises ValueError: formas ou tipos incompatíveis.
        :raises RodaError: erro da biblioteca.
        """
        kind = _resolve_dtype(a, b, dtype)
        out = self._bmm_raw(_prepare(a, kind, "a"), _prepare(b, kind, "b"), kind, gpu_only, only, max_attempts)
        return _finish(out, kind)

    def bmm_bits(self, a_bits, b_bits, dtype, *, gpu_only: bool = False, only: Optional[Sequence[str]] = None,
                 max_attempts: int = 0) -> np.ndarray:
        """Como :meth:`bmm` em meia precisão, com os bits dos elementos (veja :meth:`matmul_bits`)."""
        kind = _dtype_name(dtype)
        if kind not in _HALF:
            raise ValueError(f"roda: bmm_bits needs dtype 'float16' or 'bfloat16', got {dtype!r}")
        for name, x in (("a_bits", a_bits), ("b_bits", b_bits)):
            if not isinstance(x, np.ndarray) or x.dtype != np.uint16 or x.size == 0:
                raise ValueError(f"roda: {name} must be a non-empty numpy uint16 array")
        return self._bmm_raw(np.ascontiguousarray(a_bits), np.ascontiguousarray(b_bits), kind, gpu_only, only, max_attempts)

    def model(self, layers) -> "Model":
        """Cria um modelo residente (D-035): um MLP inteiro que sobe a cada dispositivo uma vez, e cujas ativações nunca
        passam pelo host entre as camadas.

        :param layers: sequência de camadas, na ordem em que a entrada as atravessa (1 a 256). Cada camada é uma tupla
            ``(pesos, viés, ativação)``: ``pesos`` com forma ``(entradas, saídas)`` (o **transposto** do ``weight`` do
            PyTorch, que é ``(saídas, entradas)``), ``viés`` com forma ``(saídas,)`` ou None, e ``ativação`` ``"relu"``,
            ``"sigmoid"``, ``"gelu"`` (aproximação da tangente hiperbólica; D-076), ``"none"`` ou None. A saída de uma camada tem de ser a entrada da seguinte. Tudo vira ``float32`` e é **copiado**.
        :return: o :class:`Model`. Feche com :meth:`Model.close` (ou ``with``) para devolver a memória dos dispositivos.
        :raises ValueError: camadas vazias, formas que não encaixam, ativação desconhecida ou contexto fechado.
        :raises RodaError: recusa da biblioteca (por exemplo, uma linha de uma camada acima de 2^30 multiplicações).
        """
        if not self._ctx:
            raise ValueError("roda: the context is closed")
        layers = list(layers)
        keep, c_layers, widths = self._pack_layers(layers)
        handle = self._dll.roda_model_create(self._ctx, c_layers, len(layers))
        del keep  # a biblioteca copiou os dados
        if not handle:
            message = (self._dll.roda_last_error(self._ctx) or b"").decode(errors="replace")
            raise RodaError(1, "invalid_argument", message or "roda_model_create failed")
        return Model(self, handle, tuple(widths))

    @staticmethod
    def _pack_layers(layers: list):
        """Confere as camadas ``(pesos, viés, ativação)`` e monta o vetor de ``roda_layer``; devolve ``(keep, c_layers, widths)``.

        ``keep`` guarda os arrays que os ponteiros usam e tem de viver até a chamada em C voltar.
        """
        if not 1 <= len(layers) <= 256:
            raise ValueError(f"roda: a model needs 1 to 256 layers, got {len(layers)}")
        keep, c_layers, widths = [], (_Layer * len(layers))(), []
        for i, layer in enumerate(layers):
            if not isinstance(layer, (tuple, list)) or len(layer) != 3:
                raise ValueError(f"roda: layer {i} must be a (weights, bias, activation) tuple")
            w, b, act = layer
            w = np.ascontiguousarray(np.asarray(w, dtype=np.float32))
            if w.ndim != 2 or w.size == 0:
                raise ValueError(f"roda: layer {i} weights must be a non-empty 2-D (inputs, outputs) array, got shape {w.shape}")
            k, n = w.shape
            if widths and widths[-1] != k:
                raise ValueError(f"roda: layer {i} takes {k} inputs, but layer {i - 1} gives {widths[-1]} outputs")
            act_name = "none" if act is None else str(act).lower()
            if act_name not in _ACTIVATION_CODE:
                raise ValueError(f"roda: layer {i} activation must be 'relu', 'none' or None, got {act!r}")
            bias_ptr = None
            if b is not None:
                b = np.ascontiguousarray(np.asarray(b, dtype=np.float32))
                if b.shape != (n,):
                    raise ValueError(f"roda: layer {i} bias must have shape ({n},), got {b.shape}")
                keep.append(b)
                bias_ptr = b.ctypes.data
            keep.append(w)
            c_layers[i] = _Layer(k, n, w.ctypes.data, bias_ptr, _ACTIVATION_CODE[act_name])
            if not widths:
                widths.append(int(k))
            widths.append(int(n))
        return keep, c_layers, widths

    def layered_model(self, layers, *, micro_rows: int = 0, gpu_only: bool = False, measure: bool = False,
                      only: Optional[Sequence[str]] = None) -> "LayeredModel":
        """Cria um modelo cortado por camadas (D-045, D-046): um MLP que não cabe num dispositivo, dividido em trechos de camadas entre vários.

        :param layers: como em :meth:`model` (1 a 256 tuplas ``(pesos, viés, ativação)``, pesos ``(entradas, saídas)``). Tudo vira ``float32`` e é **copiado**.
        :param micro_rows: linhas de um micro-lote para as quais o corte reserva memória (1 a 16777216); 0 = 256.
        :param gpu_only: True exclui a CPU e os drivers por software.
        :param measure: True mede a velocidade de cada dispositivo (um GEMM curto em cada) para pôr o mais rápido primeiro; False usa a ordem de :attr:`devices`.
        :param only: ids dos dispositivos que podem participar; None = todos os que têm a camada densa.
        :return: o :class:`LayeredModel`; feche com :meth:`LayeredModel.close` (ou ``with``).
        :raises ValueError: camadas inválidas, contexto fechado ou argumento fora da faixa.
        :raises RodaError: nenhum dispositivo com a camada densa, id desconhecido, ou as camadas não cabem nos dispositivos somados.
        """
        if not self._ctx:
            raise ValueError("roda: the context is closed")
        if not 0 <= int(micro_rows) <= 1 << 24:
            raise ValueError("roda: micro_rows must be 0 (default) or 1 to 16777216")
        layers = list(layers)
        keep, c_layers, widths = self._pack_layers(layers)
        o = _LayeredOpts(micro_rows=int(micro_rows), gpu_only=1 if gpu_only else 0, measure=1 if measure else 0)
        ids = None
        if only is not None:
            if isinstance(only, str):
                only = [only]
            names = [n.encode() for n in only]
            if not names:
                raise ValueError("roda: only=[] leaves no device; pass None to use all of them")
            ids = (ctypes.c_char_p * len(names))(*names)
            o.only_count = len(names)
            o.only = ctypes.cast(ids, ctypes.POINTER(ctypes.c_char_p))
        handle = self._dll.roda_layered_create(self._ctx, c_layers, len(layers), ctypes.byref(o))
        del keep, ids  # a biblioteca copiou os dados
        if not handle:
            message = (self._dll.roda_last_error(self._ctx) or b"").decode(errors="replace")
            raise RodaError(1, "invalid_argument", message or "roda_layered_create failed")
        return LayeredModel(self, handle, tuple(widths))

    def linear(self, x, weight, bias=None, **kwargs) -> np.ndarray:
        """Camada densa no formato do PyTorch: ``x @ weight.T + bias``.

        :param x: entradas ``(..., entradas)``.
        :param weight: pesos ``(saídas, entradas)``; em meia precisão se ``x`` também está.
        :param bias: viés ``(saídas,)`` ou None.
        :param kwargs: repassado a :meth:`matmul` (``dtype``, ``parts``, ``gpu_only``, ``only``, ``max_attempts``).
        :return: array ``(..., saídas)`` no tipo do cálculo. A soma do viés é feita no host, no tipo do resultado.
        """
        w = np.asarray(weight)
        if w.dtype.name not in _HALF:
            w = w.astype(np.float32, copy=False)
        out = self.matmul(x, np.ascontiguousarray(w.T), **kwargs)
        if bias is not None:
            out = out + np.asarray(bias, dtype=out.dtype)
        return out

    # ---- interno ----

    def _matmul_raw(self, a_arr, b_arr, kind, parts, gpu_only, only, max_attempts) -> np.ndarray:
        """Núcleo de matmul: arrays já contíguos, ``float32`` ou ``uint16`` (os bits da meia precisão)."""
        if b_arr.ndim != 2:
            raise ValueError(f"roda: b must be 2-D (k, n), got shape {b_arr.shape}; use bmm for batches of b")
        vector = a_arr.ndim == 1
        if vector:
            a_arr = a_arr.reshape(1, -1)
        if a_arr.shape[-1] != b_arr.shape[0]:
            raise ValueError(f"roda: shapes do not match: a {a_arr.shape} @ b {b_arr.shape}")
        lead = a_arr.shape[:-1]
        k, n = b_arr.shape
        a2 = a_arr.reshape(-1, k)
        m = a2.shape[0]
        out = np.empty((m, n), dtype=a_arr.dtype)
        opts, keep = self._opts(parts, gpu_only, only, max_attempts)
        self._call(self._dll.roda_matmul_t(self._ctx, _DTYPE_CODE[kind], m, n, k, self._ptr(a2), self._ptr(b_arr),
                                           self._ptr(out), opts))
        del keep
        return out.reshape(n) if vector else out.reshape(*lead, n)

    def _make_tensor(self, b_arr: np.ndarray, kind: str, borrow: bool = False) -> Tensor:
        """Cria o tensor a partir do array já contíguo (``float32`` ou os bits ``uint16``)."""
        if b_arr.ndim != 2:
            raise ValueError(f"roda: a tensor must be 2-D (k, n), got shape {b_arr.shape}")
        if not self._ctx:
            raise ValueError("roda: the context is closed")
        k, n = b_arr.shape
        create = self._dll.roda_tensor_create_view if borrow else self._dll.roda_tensor_create
        handle = create(self._ctx, _DTYPE_CODE[kind], k, n, self._ptr(b_arr))
        if not handle:
            message = (self._dll.roda_last_error(self._ctx) or b"").decode(errors="replace")
            raise RodaError(1, "invalid_argument", message or "roda_tensor_create failed")
        return Tensor(self, handle, (int(k), int(n)), kind, keep=b_arr if borrow else None)

    def _tensor_kind(self, t: Tensor, dtype) -> str:
        """Confere que o tensor é deste contexto e está aberto; devolve o tipo dele (``dtype``, se dado, tem de ser o mesmo)."""
        if t._ctx is not self:
            raise ValueError("roda: the tensor belongs to another context")
        if t.closed:
            raise ValueError("roda: the tensor is closed")
        if dtype is not None and _dtype_name(dtype) != t.dtype:
            raise ValueError(f"roda: dtype {dtype!r} does not match the tensor ({t.dtype}); create another tensor")
        return t.dtype

    def _matmul_tensor(self, a_arr, t: Tensor, parts, gpu_only, only, max_attempts) -> np.ndarray:
        """Núcleo de matmul com ``b`` residente: ``a_arr`` já contíguo, no tipo do tensor (``float32`` ou bits)."""
        vector = a_arr.ndim == 1
        if vector:
            a_arr = a_arr.reshape(1, -1)
        k, n = t.shape
        if a_arr.shape[-1] != k:
            raise ValueError(f"roda: shapes do not match: a {a_arr.shape} @ tensor {t.shape}")
        lead = a_arr.shape[:-1]
        a2 = a_arr.reshape(-1, k)
        m = a2.shape[0]
        out = np.empty((m, n), dtype=a_arr.dtype)
        opts, keep = self._opts(parts, gpu_only, only, max_attempts)
        self._call(self._dll.roda_matmul_resident(self._ctx, m, self._ptr(a2), t._handle, self._ptr(out), opts))
        del keep
        return out.reshape(n) if vector else out.reshape(*lead, n)

    def _model_forward(self, model: "Model", x, parts, gpu_only, only, max_attempts) -> np.ndarray:
        """Núcleo de :meth:`Model.forward`: confere o modelo e as formas e chama a biblioteca."""
        if model._ctx is not self:
            raise ValueError("roda: the model belongs to another context")
        if model.closed:
            raise ValueError("roda: the model is closed")
        arr = np.ascontiguousarray(np.asarray(x, dtype=np.float32))
        vector = arr.ndim == 1
        if vector:
            arr = arr.reshape(1, -1)
        if arr.ndim < 2 or arr.shape[-1] != model.input_width or arr.size == 0:
            raise ValueError(f"roda: x must have shape (..., {model.input_width}), got {np.shape(x)}")
        lead = arr.shape[:-1]
        x2 = arr.reshape(-1, model.input_width)
        m = x2.shape[0]
        out = np.empty((m, model.output_width), dtype=np.float32)
        opts, keep = self._opts(parts, gpu_only, only, max_attempts)
        self._call(self._dll.roda_model_forward(self._ctx, model._handle, m,
                                                x2.ctypes.data_as(ctypes.POINTER(ctypes.c_float)),
                                                out.ctypes.data_as(ctypes.POINTER(ctypes.c_float)), opts))
        del keep
        return out.reshape(model.output_width) if vector else out.reshape(*lead, model.output_width)

    def _layered_forward(self, model: "LayeredModel", x, micro_batches: int) -> np.ndarray:
        """Núcleo de :meth:`LayeredModel.forward`."""
        if not self._ctx:
            raise ValueError("roda: the context is closed")
        if model._ctx is not self:
            raise ValueError("roda: the model belongs to another context")
        if model.closed:
            raise ValueError("roda: the model is closed")
        if not 0 <= int(micro_batches) <= 0xFFFFFFFF:
            raise ValueError("roda: micro_batches must be 0 to 4294967295")
        arr = np.ascontiguousarray(np.asarray(x, dtype=np.float32))
        vector = arr.ndim == 1
        if vector:
            arr = arr.reshape(1, -1)
        if arr.ndim < 2 or arr.shape[-1] != model.input_width or arr.size == 0:
            raise ValueError(f"roda: x must have shape (..., {model.input_width}), got {np.shape(x)}")
        lead = arr.shape[:-1]
        x2 = arr.reshape(-1, model.input_width)
        m = x2.shape[0]
        out = np.empty((m, model.output_width), dtype=np.float32)
        self._check(self._dll.roda_layered_forward(self._ctx, model._handle, m, x2.ctypes.data_as(ctypes.POINTER(ctypes.c_float)),
                                                   out.ctypes.data_as(ctypes.POINTER(ctypes.c_float)), int(micro_batches)))
        return out.reshape(model.output_width) if vector else out.reshape(*lead, model.output_width)

    def _layered_readmit(self, model) -> int:
        """Chama ``roda_layered_readmit`` e devolve quantos dispositivos voltaram."""
        count = ctypes.c_size_t(0)
        self._check(self._dll.roda_layered_readmit(self._ctx, model._handle, ctypes.byref(count)))
        return int(count.value)

    def _bmm_raw(self, a_arr, b_arr, kind, gpu_only, only, max_attempts) -> np.ndarray:
        """Núcleo de bmm: arrays já contíguos, ``float32`` ou ``uint16``."""
        if a_arr.ndim != 3 or b_arr.ndim != 3 or a_arr.shape[0] != b_arr.shape[0] or a_arr.shape[2] != b_arr.shape[1]:
            raise ValueError(f"roda: bmm needs a (B, m, k) and b (B, k, n), got {a_arr.shape} and {b_arr.shape}")
        count, m, k = a_arr.shape
        n = b_arr.shape[2]
        out = np.empty((count, m, n), dtype=a_arr.dtype)
        opts, keep = self._opts(0, gpu_only, only, max_attempts)
        self._call(self._dll.roda_bmm_t(self._ctx, _DTYPE_CODE[kind], count, m, n, k, self._ptr(a_arr), self._ptr(b_arr),
                                        self._ptr(out), opts))
        del keep
        return out

    def _read_devices(self) -> list[Device]:
        devices = []
        for i in range(self._dll.roda_device_count(self._ctx)):
            d = _DeviceDesc()
            self._check(self._dll.roda_device_get(self._ctx, i, ctypes.byref(d)))
            devices.append(
                Device(d.id.decode(), d.name.decode(errors="replace"), d.backend.decode(),
                       d.driver.decode(errors="replace"), bool(d.is_software), bool(d.has_gemm),
                       int(d.memory_bytes), int(d.budget_bytes), bool(d.has_gemm_f16), bool(d.has_gemm_bf16),
                       bool(d.has_dense))
            )
        return devices

    def _opts(self, parts, gpu_only, only, max_attempts):
        """Monta ``roda_matmul_opts``; devolve também o que precisa viver até a chamada voltar."""
        if not 0 <= int(parts) <= 0xFFFFFFFF or not 0 <= int(max_attempts) <= 16:
            raise ValueError("roda: parts must be >= 0 and max_attempts 0-16")
        o = _MatmulOpts(parts=int(parts), gpu_only=1 if gpu_only else 0, max_attempts=int(max_attempts))
        keep = None
        if only is not None:
            if isinstance(only, str):
                only = [only]
            ids = [s.encode() for s in only]
            if not ids:
                raise ValueError("roda: only=[] leaves no device; pass None to use all of them")
            keep = (ctypes.c_char_p * len(ids))(*ids)
            o.only_count = len(ids)
            o.only = ctypes.cast(keep, ctypes.POINTER(ctypes.c_char_p))
        return ctypes.byref(o), (o, keep)

    @staticmethod
    def _ptr(arr: np.ndarray):
        return arr.ctypes.data_as(ctypes.c_void_p)

    def _check(self, status: int) -> None:
        if status != 0:
            raise RodaError(status, self._dll.roda_status_name(status).decode(),
                            (self._dll.roda_last_error(self._ctx) or b"").decode(errors="replace"))

    def _call(self, status: int) -> None:
        """Confere o retorno de uma conta e atualiza :attr:`last_shares`."""
        self.last_shares = []
        self._check(status)
        shares = []
        for i in range(self._dll.roda_last_share_count(self._ctx)):
            s = _Share()
            self._check(self._dll.roda_last_share(self._ctx, i, ctypes.byref(s)))
            shares.append(Share(s.id.decode(), int(s.tasks), int(s.rows), float(s.busy_ms)))
        self.last_shares = shares

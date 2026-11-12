"""Salvamento automático de progresso para trabalhos longos (treino, lotes grandes de inferência).

Uma queda de energia não avisa: não existe "salvar na hora da queda". O que protege o progresso é
salvar **periodicamente** de um jeito que uma queda no meio da gravação não estrague o arquivo
anterior. É isso que o :class:`Checkpointer` faz:

- grava num arquivo temporário, força a ida ao disco (``fsync``) e só então troca o nome (a troca é
  atômica): ou existe o arquivo novo inteiro, ou o antigo intacto;
- cada arquivo leva a soma SHA-256 do conteúdo; na volta, um arquivo cortado ou corrompido é
  ignorado e vale o anterior;
- :meth:`Checkpointer.maybe_save` só grava se passou o intervalo, e o intervalo cresce sozinho para
  o tempo gasto salvando nunca passar de 5% do tempo de execução (não trava a máquina salvando);
- dentro de um ``with``, um erro (dispositivo perdido, rede caída), Ctrl+C ou o sinal de término
  (SIGTERM, que o sistema manda ao desligar) fazem um último salvamento antes de sair.

Exemplo com PyTorch::

    import torch
    from roda.checkpoint import Checkpointer
    ck = Checkpointer("ckpt/", every_s=120, dump=lambda f, s: torch.save(s, f), load=torch.load)
    found = ck.load()
    if found:
        state, step = found
        model.load_state_dict(state["model"]); start = step + 1
    with ck.watching(lambda: ({"model": model.state_dict()}, step)):
        for step in range(start, steps):
            treina_um_passo()
            ck.maybe_save({"model": model.state_dict()}, step)

Sem ``dump``/``load``, o estado é um dicionário de arrays do NumPy (``numpy.savez``).
"""

from __future__ import annotations

import contextlib
import hashlib
import io
import os
import signal
import threading
import time
from pathlib import Path
from typing import Any, Callable, Optional, Tuple, Union

import numpy as np

__all__ = ["Checkpointer"]

#: Bytes da soma SHA-256 no fim de cada arquivo.
_DIGEST_BYTES = 32

#: Fração máxima do tempo de execução gasta salvando (0 a 1); 0,05 = 5%.
_MAX_OVERHEAD = 0.05

#: Algarismos do número do passo no nome do arquivo (ordem alfabética = ordem dos passos).
_STEP_DIGITS = 12


def _dump_npz(f, state) -> None:
    """Padrão: dicionário de arrays -> ``numpy.savez``."""
    np.savez(f, **state)


def _load_npz(f) -> dict:
    """Padrão: lê o que :func:`_dump_npz` gravou (sem ``pickle``)."""
    with np.load(f, allow_pickle=False) as data:
        return {k: data[k] for k in data.files}


class Checkpointer:
    """Salva e recupera o estado de um trabalho longo numa pasta.

    :param directory: pasta dos arquivos (criada se não existir).
    :param every_s: intervalo mínimo entre salvamentos de :meth:`maybe_save`, em segundos (>= 0).
    :param keep: quantos arquivos manter, do mais novo para trás (>= 1; 2 = o atual e uma reserva).
    :param dump: função ``dump(arquivo, estado)`` que grava o estado num arquivo binário aberto;
        None = dicionário de arrays do NumPy.
    :param load: função ``load(arquivo)`` que lê o que ``dump`` gravou; None = o par do padrão.
    :param name: prefixo dos arquivos (letras, números, ``-`` e ``_``).
    :param clock: relógio monotônico em segundos; None = ``time.monotonic`` (trocado nos testes).
    :raises ValueError: argumento fora da faixa.
    """

    def __init__(self, directory: Union[str, os.PathLike], every_s: float = 60.0, keep: int = 2,
                 dump: Optional[Callable[[Any, Any], None]] = None, load: Optional[Callable[[Any], Any]] = None,
                 name: str = "ckpt", clock: Optional[Callable[[], float]] = None):
        if every_s < 0 or keep < 1:
            raise ValueError("roda: every_s must be >= 0 and keep >= 1")
        if not name or not all(c.isalnum() or c in "-_" for c in name):
            raise ValueError(f"roda: bad checkpoint name {name!r} (letters, digits, '-' and '_')")
        if (dump is None) != (load is None):
            raise ValueError("roda: pass both dump and load, or neither")
        self.directory = Path(directory)
        self.directory.mkdir(parents=True, exist_ok=True)
        self.every_s = float(every_s)
        self.keep = int(keep)
        self.name = name
        self._dump = dump or _dump_npz
        self._load = load or _load_npz
        self._clock = clock or time.monotonic
        self._last_save: Optional[float] = None  # instante do último salvamento (relógio monotônico)
        self._last_cost = 0.0  # quanto o último salvamento demorou, em segundos
        self._last_step = -1
        self.saves = 0  #: Salvamentos feitos por este objeto.

    # ---- gravar ----

    def save(self, state: Any, step: Optional[int] = None) -> Path:
        """Salva agora, de forma atômica, e apaga os arquivos além de ``keep``.

        :param state: o estado (o que ``dump`` aceita).
        :param step: número do passo (>= 0); None = o último mais um.
        :return: o arquivo gravado.
        :raises OSError: disco cheio ou sem permissão; o arquivo anterior continua intacto.
        """
        if step is None:
            step = self._last_step + 1
        if step < 0 or step >= 10 ** _STEP_DIGITS:
            raise ValueError(f"roda: step {step} out of range")
        started = self._clock()
        buf = io.BytesIO()
        self._dump(buf, state)
        payload = buf.getvalue()
        final = self.directory / f"{self.name}-{step:0{_STEP_DIGITS}d}.ckpt"
        tmp = final.with_suffix(".tmp")
        with open(tmp, "wb") as f:
            f.write(payload)
            f.write(hashlib.sha256(payload).digest())
            f.flush()
            os.fsync(f.fileno())  # o conteúdo tem de estar no disco antes de o nome valer
        os.replace(tmp, final)
        dir_fd = os.open(self.directory, os.O_RDONLY)
        try:
            os.fsync(dir_fd)  # e a troca de nome também
        finally:
            os.close(dir_fd)
        for old in self._files()[:-self.keep]:
            with contextlib.suppress(OSError):
                old.unlink()
        now = self._clock()
        self._last_cost = max(0.0, now - started)
        self._last_save = now
        self._last_step = step
        self.saves += 1
        return final

    def maybe_save(self, state: Any, step: Optional[int] = None) -> bool:
        """Salva se já passou o intervalo; chame a cada passo do trabalho (é barato quando não salva).

        O intervalo é o maior entre ``every_s`` e 20 vezes a duração do último salvamento (5% do
        tempo, no máximo, gasto salvando). O primeiro chamado só marca o início da contagem.

        :param state: o estado, ou uma função sem argumentos que o devolve (só chamada se for salvar,
            para não pagar o custo de montar o estado à toa).
        :param step: número do passo; None = o último mais um.
        :return: True se salvou.
        """
        now = self._clock()
        if self._last_save is None:
            self._last_save = now
            return False
        if now - self._last_save < max(self.every_s, self._last_cost / _MAX_OVERHEAD):
            return False
        self.save(state() if callable(state) else state, step)
        return True

    # ---- recuperar ----

    def load(self) -> Optional[Tuple[Any, int]]:
        """Devolve o salvamento mais novo que está inteiro.

        :return: ``(estado, passo)``, ou None se não há nenhum válido. Um arquivo cortado ou com a
            soma errada (queda no meio da gravação, disco com defeito) é pulado e vale o anterior.
        """
        for path in reversed(self._files()):
            try:
                raw = path.read_bytes()
            except OSError:
                continue
            payload, digest = raw[:-_DIGEST_BYTES], raw[-_DIGEST_BYTES:]
            if len(raw) <= _DIGEST_BYTES or hashlib.sha256(payload).digest() != digest:
                continue
            step = int(path.stem.rsplit("-", 1)[1])
            self._last_step = max(self._last_step, step)
            return self._load(io.BytesIO(payload)), step
        return None

    # ---- proteger um trecho ----

    @contextlib.contextmanager
    def watching(self, get_state: Callable[[], Tuple[Any, Optional[int]]]):
        """Protege um trecho: ao sair dele por erro, Ctrl+C ou SIGTERM, salva uma última vez.

        :param get_state: função sem argumentos que devolve ``(estado, passo)`` no momento da saída.

        A saída normal (o trabalho terminou) também salva. O SIGTERM só é tratado na thread
        principal (limite do Python); fora dela, só erros e a saída normal salvam. Uma queda de
        energia não passa por aqui: contra ela vale o :meth:`maybe_save` periódico.
        """
        previous = None
        main = threading.current_thread() is threading.main_thread()
        if main:
            def on_term(signum, frame):  # vira uma exceção para a pilha desenrolar e cair no finally
                raise SystemExit(128 + signum)
            previous = signal.signal(signal.SIGTERM, on_term)
        try:
            yield self
        finally:
            if main:
                signal.signal(signal.SIGTERM, previous)
            state, step = get_state()
            self.save(state, step)

    # ---- interno ----

    def _files(self) -> list:
        """Arquivos de salvamento desta série, do mais antigo ao mais novo."""
        return sorted(p for p in self.directory.glob(f"{self.name}-*.ckpt")
                      if p.stem.rsplit("-", 1)[-1].isdigit())

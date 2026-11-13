"""Configuração do RODA para quem usa a biblioteca num projeto (D-025).

De onde vem cada valor, do mais forte ao mais fraco:

1. argumento explícito em ``roda.Context(...)``;
2. variáveis de ambiente: ``RODA_REMOTES`` (servidores separados por vírgula: ``"192.168.50.125:7700,10.0.0.9"``;
   vazio = nenhum), ``RODA_KEY_FILE`` (caminho da chave), ``RODA_TIMEOUT_MS`` (500 a 600000; 0 = padrão);
3. arquivo ``$RODA_CONFIG``, senão ``$XDG_CONFIG_HOME/roda/config.toml``, senão ``~/.config/roda/config.toml``::

       remotes = ["192.168.50.125:7700"]
       key_file = "roda.key"          # relativo à pasta deste arquivo
       timeout_ms = 30000

4. padrão: nenhum servidor remoto (só os dispositivos desta máquina), chave ``roda.key`` na pasta atual.

Um arquivo ou uma variável com valor errado é erro (``ValueError``), nunca ignorado: uma configuração que não vale
calada faria o programa rodar só com as placas locais sem ninguém perceber.
"""

from __future__ import annotations

import os
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Mapping, Optional

__all__ = ["Settings", "load", "config_path"]

#: Menor e maior prazo aceito por pedido a um servidor, em milissegundos (os mesmos da API em C).
TIMEOUT_MIN_MS, TIMEOUT_MAX_MS = 500, 600000

#: Chaves aceitas no arquivo de configuração.
_FILE_KEYS = {"remotes", "key_file", "timeout_ms"}


@dataclass(frozen=True)
class Settings:
    """Configuração resolvida, com a origem de cada valor (para o diagnóstico ``python -m roda``)."""

    remotes: tuple = ()  #: Servidores ``"host:porta"`` (ou ``"host"``, porta 7700).
    key_file: str = "roda.key"  #: Caminho da chave compartilhada.
    timeout_ms: int = 0  #: Prazo de cada pedido, ms; 0 = padrão da biblioteca (30000).
    sources: dict = field(default_factory=dict)  #: Para cada campo: "argumento", "ambiente", "arquivo" ou "padrão".
    file: Optional[str] = None  #: Arquivo de configuração lido, ou None se nenhum existia.


def config_path(env: Optional[Mapping[str, str]] = None) -> Path:
    """Caminho do arquivo de configuração (pode não existir).

    :param env: ambiente a usar; None = ``os.environ``.
    :return: ``$RODA_CONFIG``, senão ``$XDG_CONFIG_HOME/roda/config.toml``, senão ``~/.config/roda/config.toml``.
    """
    env = os.environ if env is None else env
    if env.get("RODA_CONFIG"):
        return Path(env["RODA_CONFIG"])
    base = env.get("XDG_CONFIG_HOME") or str(Path.home() / ".config")
    return Path(base) / "roda" / "config.toml"


def _timeout(value: Any, where: str) -> int:
    try:
        ms = int(value)
    except (TypeError, ValueError):
        raise ValueError(f"roda: {where}: timeout_ms must be an integer, got {value!r}") from None
    if ms != 0 and not TIMEOUT_MIN_MS <= ms <= TIMEOUT_MAX_MS:
        raise ValueError(f"roda: {where}: timeout_ms must be 0 or {TIMEOUT_MIN_MS}-{TIMEOUT_MAX_MS}, got {ms}")
    return ms


def _read_file(path: Path) -> dict:
    """Lê o TOML; erro de sintaxe, chave desconhecida ou tipo errado é ``ValueError`` com o caminho."""
    try:
        import tomllib  # Python 3.11+
    except ModuleNotFoundError:  # pragma: no cover - Python 3.10
        raise ValueError(f"roda: {path}: reading the config file needs Python 3.11+ (tomllib)") from None
    try:
        with open(path, "rb") as f:
            data = tomllib.load(f)
    except tomllib.TOMLDecodeError as exc:
        raise ValueError(f"roda: {path}: {exc}") from None
    unknown = set(data) - _FILE_KEYS
    if unknown:
        raise ValueError(f"roda: {path}: unknown key(s) {sorted(unknown)}; known: {sorted(_FILE_KEYS)}")
    if "remotes" in data and not (isinstance(data["remotes"], list) and all(isinstance(r, str) for r in data["remotes"])):
        raise ValueError(f"roda: {path}: remotes must be a list of \"host:port\" strings")
    if "key_file" in data and not isinstance(data["key_file"], str):
        raise ValueError(f"roda: {path}: key_file must be a string")
    return data


def load(remotes: Any = None, key_file: Any = None, timeout_ms: Any = None,
         env: Optional[Mapping[str, str]] = None) -> Settings:
    """Resolve a configuração (argumento > ambiente > arquivo > padrão).

    :param remotes: lista explícita (``[]`` = nenhum servidor, ignora ambiente e arquivo); None = não dado.
    :param key_file: caminho explícito; None = não dado.
    :param timeout_ms: prazo explícito; None = não dado.
    :param env: ambiente a usar; None = ``os.environ`` (trocado nos testes).
    :return: a configuração e a origem de cada valor.
    :raises ValueError: valor inválido em qualquer origem.
    """
    env = os.environ if env is None else env
    path = config_path(env)
    data = _read_file(path) if path.is_file() else {}
    sources = {}

    if remotes is not None:
        rs, sources["remotes"] = tuple(remotes), "argumento"
    elif "RODA_REMOTES" in env:
        rs = tuple(r.strip() for r in env["RODA_REMOTES"].split(",") if r.strip())
        sources["remotes"] = "ambiente"
    elif "remotes" in data:
        rs, sources["remotes"] = tuple(data["remotes"]), "arquivo"
    else:
        rs, sources["remotes"] = (), "padrão"

    if key_file is not None:
        kf, sources["key_file"] = os.fspath(key_file), "argumento"
    elif env.get("RODA_KEY_FILE"):
        kf, sources["key_file"] = env["RODA_KEY_FILE"], "ambiente"
    elif "key_file" in data:
        kf = data["key_file"]
        # Relativo à pasta do arquivo: o mesmo config.toml funciona de qualquer pasta de trabalho.
        kf = str((path.parent / kf).resolve()) if not os.path.isabs(kf) else kf
        sources["key_file"] = "arquivo"
    else:
        kf, sources["key_file"] = "roda.key", "padrão"

    if timeout_ms is not None:
        to, sources["timeout_ms"] = _timeout(timeout_ms, "argument"), "argumento"
    elif env.get("RODA_TIMEOUT_MS"):
        to, sources["timeout_ms"] = _timeout(env["RODA_TIMEOUT_MS"], "RODA_TIMEOUT_MS"), "ambiente"
    elif "timeout_ms" in data:
        to, sources["timeout_ms"] = _timeout(data["timeout_ms"], str(path)), "arquivo"
    else:
        to, sources["timeout_ms"] = 0, "padrão"

    return Settings(rs, kf, to, sources, str(path) if path.is_file() else None)

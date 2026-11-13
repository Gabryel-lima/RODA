#!/usr/bin/env python3
"""Testes do módulo Python do RODA (D-021).

Uso: tests/python_test.py <caso> <libroda.so> <binário roda>
  numpy   matmul/bmm/linear contra o NumPy, formas, erros e relatório
  remote  sobe um `roda serve` em loopback e confere que um dispositivo remoto calcula certo
  torch   adaptador do PyTorch: matmul, Linear e offload_linears contra o próprio PyTorch
  tf      adaptador do TensorFlow: matmul e Dense contra o próprio TensorFlow
  checkpoint  salvamento automático: atômico, soma conferida, intervalo, reserva, erro e SIGTERM
  config  de onde vem cada valor (argumento > ambiente > arquivo > padrão), erros que não podem passar calados,
          e o Context usando a configuração; python -m roda
Sai com 77 (pulado no CTest) quando o NumPy, o PyTorch ou o TensorFlow do caso não existe: nunca 0.
"""
import os
import re
import subprocess
import sys
import tempfile
import time

SKIP = 77
case, lib, roda_bin = sys.argv[1], sys.argv[2], sys.argv[3]
os.environ["RODA_LIB"] = lib
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "python"))

try:
    import numpy as np
except ImportError:
    print("python_test: numpy ausente; pulado")
    sys.exit(SKIP)

import roda  # noqa: E402

failures = 0


def check(cond, what):
    """Conta e imprime uma falha sem interromper os outros casos."""
    global failures
    if not cond:
        failures += 1
        print(f"FALHOU: {what}", file=sys.stderr)


def close(got, want, what):
    """Confere dois arrays com a tolerância de uma soma de k termos em float32."""
    ok = got.shape == want.shape and np.allclose(got, want, rtol=1e-4, atol=1e-4)
    check(ok, f"{what}: forma {got.shape} vs {want.shape}, erro máx "
              f"{float(np.max(np.abs(got - want))) if got.shape == want.shape else 'n/a'}")


def raises(exc, fn, what):
    try:
        fn()
    except exc:
        return
    except Exception as other:  # noqa: BLE001
        check(False, f"{what}: esperava {exc.__name__}, veio {type(other).__name__}: {other}")
        return
    check(False, f"{what}: esperava {exc.__name__}, não veio erro")


def case_numpy():
    rng = np.random.default_rng(7)
    with roda.Context() as ctx:
        check(len(ctx.devices) >= 1, "sem dispositivos")
        check(any(d.id == "cpu:0" and d.has_gemm for d in ctx.devices), "cpu:0 ausente ou sem gemm")
        check(ctx.version != "", "versão vazia")
        a = rng.standard_normal((37, 41), dtype=np.float32)
        b = rng.standard_normal((41, 29), dtype=np.float32)
        c = ctx.matmul(a, b, parts=5)
        close(c, a @ b, "matmul 37x41 @ 41x29 em 5 blocos")
        check(sum(s.rows for s in ctx.last_shares) == 37, f"linhas no relatório: {ctx.last_shares}")
        check(sum(s.tasks for s in ctx.last_shares) == 5, f"tarefas no relatório: {ctx.last_shares}")
        check(c.dtype == np.float32, "saída não é float32")
        # Só a CPU.
        c = ctx.matmul(a, b, parts=3, only=["cpu:0"])
        close(c, a @ b, "matmul só na cpu:0")
        check([s.id for s in ctx.last_shares] == ["cpu:0"], f"only=cpu:0 ignorado: {ctx.last_shares}")
        c = ctx.matmul(a, b, only="cpu:0")
        check([s.id for s in ctx.last_shares] == ["cpu:0"], "only como texto simples ignorado")
        # Entrada em float64 e não contígua: convertida sem mudar o resultado.
        a64 = rng.standard_normal((12, 82))[:, ::2]
        close(ctx.matmul(a64, b), (a64 @ b.astype(np.float64)).astype(np.float32), "float64 não contíguo")
        # Dimensões da frente viram linhas; vetor vira (1, k) e volta (n,).
        x = rng.standard_normal((3, 4, 41), dtype=np.float32)
        close(ctx.matmul(x, b), x @ b, "lote (3, 4, 41) @ (41, 29)")
        v = rng.standard_normal(41, dtype=np.float32)
        close(ctx.matmul(v, b), v @ b, "vetor (41,) @ (41, 29)")
        # Lote de pares independentes.
        ba = rng.standard_normal((6, 5, 3), dtype=np.float32)
        bb = rng.standard_normal((6, 3, 7), dtype=np.float32)
        close(ctx.bmm(ba, bb), ba @ bb, "bmm 6 x (5x3 @ 3x7)")
        check(sum(s.tasks for s in ctx.last_shares) == 6, f"bmm: tarefas {ctx.last_shares}")
        # Camada densa no formato do PyTorch (pesos saídas x entradas).
        w = rng.standard_normal((29, 41), dtype=np.float32)
        bias = rng.standard_normal(29, dtype=np.float32)
        close(ctx.linear(x, w, bias), x @ w.T + bias, "linear com viés")
        close(ctx.linear(x, w), x @ w.T, "linear sem viés")
        # Grande o bastante para o corte automático (2^24 multiplicações): mais de um bloco.
        ga = rng.standard_normal((256, 256), dtype=np.float32)
        gb = rng.standard_normal((256, 256), dtype=np.float32)
        close(ctx.matmul(ga, gb), ga @ gb, "matmul 256^3 com corte automático")
        check(sum(s.tasks for s in ctx.last_shares) > 1, f"256^3 não foi cortada: {ctx.last_shares}")
        # gpu_only: ou não há GPU de verdade (erro claro), ou nenhum dispositivo por software trabalha.
        soft = {d.id for d in ctx.devices if d.is_software}
        try:
            close(ctx.matmul(a, b, parts=4, gpu_only=True), a @ b, "matmul gpu_only")
            check(not any(s.id in soft for s in ctx.last_shares), f"gpu_only usou software: {ctx.last_shares}")
        except roda.RodaError as e:
            check(e.status_name == "unavailable" and len(soft) == len([d for d in ctx.devices if d.has_gemm]),
                  f"gpu_only falhou com GPU presente: {e}")
        # Erros de forma e de opção.
        raises(ValueError, lambda: ctx.matmul(a, a), "formas incompatíveis")
        raises(ValueError, lambda: ctx.matmul(a, x), "b com 3 dimensões")
        raises(ValueError, lambda: ctx.matmul(np.zeros((0, 41), np.float32), b), "a vazio")
        raises(ValueError, lambda: ctx.bmm(ba, b), "bmm com b 2-D")
        raises(ValueError, lambda: ctx.matmul(a, b, only=[]), "only vazio")
        raises(ValueError, lambda: ctx.matmul(a, b, max_attempts=17), "max_attempts 17")
        try:
            ctx.matmul(a, b, only=["vulkan:99"])
            check(False, "dispositivo inexistente aceito")
        except roda.RodaError as e:
            check(e.status_name == "invalid_argument" and "vulkan:99" in str(e), f"erro errado: {e}")
        check(ctx.last_shares == [], "relatório não foi limpo depois do erro")
    # Fechado: close de novo não faz nada.
    ctx.close()
    raises(FileNotFoundError, lambda: roda.Context(lib="/nao/existe/libroda.so"), "lib inexistente")
    raises(ValueError, lambda: roda.Context(remotes=["host:99999"]), "porta fora da faixa")
    raises(roda.RodaError, lambda: roda.Context(remotes=["127.0.0.1:7700"], key_file="/nao/existe.key"),
           "chave inexistente")


def start_server(tmp):
    """Sobe `roda serve` numa porta livre do loopback; devolve (processo, porta, chave)."""
    key = os.path.join(tmp, "k.key")
    subprocess.run([roda_bin, "keygen", "--out", key], check=True, stdout=subprocess.DEVNULL)
    log = open(os.path.join(tmp, "serve.log"), "w+")
    proc = subprocess.Popen([roda_bin, "--log", "error", "serve", "--key-file", key, "--listen", "127.0.0.1:0"],
                            stdout=log, stderr=subprocess.STDOUT)
    port = None
    for _ in range(100):  # espera a linha "listening on", não um tempo fixo
        log.seek(0)
        m = re.search(r"listening on 127\.0\.0\.1:(\d+)", log.read())
        if m:
            port = int(m.group(1))
            break
        if proc.poll() is not None:
            break
        time.sleep(0.1)
    if port is None:
        proc.kill()
        log.seek(0)
        raise RuntimeError("serve não disse a porta: " + log.read())
    return proc, port, key


def case_remote():
    rng = np.random.default_rng(11)
    with tempfile.TemporaryDirectory() as tmp:
        proc, port, key = start_server(tmp)
        try:
            with roda.Context(remotes=[f"127.0.0.1:{port}"], key_file=key) as ctx:
                remote = [d for d in ctx.devices if d.backend == "remote" and d.has_gemm]
                check(len(remote) >= 1, f"nenhum dispositivo remoto: {[d.id for d in ctx.devices]}")
                if remote:
                    a = rng.standard_normal((33, 20), dtype=np.float32)
                    b = rng.standard_normal((20, 17), dtype=np.float32)
                    c = ctx.matmul(a, b, parts=4, only=[remote[0].id])
                    close(c, a @ b, "matmul só no remoto")
                    check([s.id for s in ctx.last_shares] == [remote[0].id] and ctx.last_shares[0].rows == 33,
                          f"o remoto não fez tudo: {ctx.last_shares}")
                    # Local e remoto juntos: o resultado continua certo e todas as linhas aparecem.
                    c = ctx.matmul(a, b, parts=8)
                    close(c, a @ b, "matmul local + remoto")
                    check(sum(s.rows for s in ctx.last_shares) == 33, f"linhas: {ctx.last_shares}")
            # Chave errada: o servidor recusa e o contexto abre só com os locais.
            wrong = os.path.join(tmp, "w.key")
            subprocess.run([roda_bin, "keygen", "--out", wrong], check=True, stdout=subprocess.DEVNULL)
            with roda.Context(remotes=[("127.0.0.1", port)], key_file=wrong) as ctx:
                check(not any(d.backend == "remote" for d in ctx.devices), "chave errada abriu dispositivos remotos")
        finally:
            proc.terminate()
            proc.wait(timeout=20)


def case_torch():
    try:
        import torch
    except ImportError:
        print("python_test torch: PyTorch ausente; pulado")
        sys.exit(SKIP)
    import roda.torch as rt

    torch.manual_seed(3)
    with roda.Context() as ctx:
        a, b = torch.randn(30, 24), torch.randn(24, 18)
        y = rt.matmul(ctx, a, b, parts=3)
        check(torch.allclose(y, a @ b, rtol=1e-4, atol=1e-4), "torch matmul")
        check(y.dtype == a.dtype and y.device == a.device and not y.requires_grad, "tipo/dispositivo/grad do resultado")
        a64 = torch.randn(4, 30, 24, dtype=torch.float64)
        y = rt.matmul(ctx, a64, b)
        check(y.dtype == torch.float64 and torch.allclose(y, a64 @ b.double(), rtol=1e-4, atol=1e-4), "torch float64 em lote")
        # Um modelo pronto: as nn.Linear são trocadas e a saída tem de ser a mesma do PyTorch.
        model = torch.nn.Sequential(
            torch.nn.Linear(64, 128), torch.nn.ReLU(),
            torch.nn.Sequential(torch.nn.Linear(128, 96, bias=False), torch.nn.Tanh()),
            torch.nn.Linear(96, 10),
        )
        x = torch.randn(50, 64)
        with torch.no_grad():
            want = model(x)
        swapped = rt.offload_linears(model, ctx)
        check(swapped == 3, f"trocou {swapped} camadas, esperado 3 (uma está aninhada)")
        check(rt.offload_linears(model, ctx) == 0, "trocou de novo camadas já trocadas")
        with torch.no_grad():
            got = model(x)
        check(torch.allclose(got, want, rtol=1e-3, atol=1e-4), f"modelo: erro máx {float((got - want).abs().max())}")
        check(sum(s.rows for s in ctx.last_shares) == 50, f"última camada: linhas {ctx.last_shares}")
        # min_weights: só as camadas grandes saem.
        model2 = torch.nn.Sequential(torch.nn.Linear(4, 4), torch.nn.Linear(4, 300))
        check(rt.offload_linears(model2, ctx, min_weights=1000) == 1, "min_weights não filtrou")
        check(isinstance(model2[0], torch.nn.Linear) and isinstance(model2[1], rt.Linear), "camada errada trocada")


def case_tf():
    try:
        import tensorflow as tf
    except ImportError:
        print("python_test tf: TensorFlow ausente; pulado")
        sys.exit(SKIP)
    import roda.tf as rtf

    tf.random.set_seed(5)
    with roda.Context() as ctx:
        a, b = tf.random.normal((30, 24)), tf.random.normal((24, 18))
        y = rtf.matmul(ctx, a, b, parts=3)
        check(np.allclose(y.numpy(), (a @ b).numpy(), rtol=1e-4, atol=1e-4), "tf matmul")
        check(tuple(y.shape) == (30, 18), f"tf forma {y.shape}")

        @tf.function
        def graph(u, v):
            return rtf.matmul(ctx, u, v)

        check(np.allclose(graph(a, b).numpy(), (a @ b).numpy(), rtol=1e-4, atol=1e-4), "tf matmul em tf.function")
        dense = tf.keras.layers.Dense(12, activation="relu")
        x = tf.random.normal((20, 24))
        want = dense(x)
        got = rtf.Dense(ctx, dense)(x)
        check(np.allclose(got.numpy(), want.numpy(), rtol=1e-4, atol=1e-4), "tf Dense")


def case_checkpoint():
    import signal
    from roda.checkpoint import Checkpointer

    with tempfile.TemporaryDirectory() as tmp:
        now = [0.0]
        ck = Checkpointer(tmp, every_s=10, keep=2, clock=lambda: now[0])
        check(ck.load() is None, "pasta vazia devolveu um salvamento")
        st = lambda v: {"w": np.full((3, 2), v, dtype=np.float32), "n": np.array([v])}  # noqa: E731
        # Intervalo: o primeiro chamado só marca o início; antes de 10 s não salva; depois salva.
        check(ck.maybe_save(st(0), 0) is False, "salvou no primeiro chamado")
        now[0] = 9.9
        check(ck.maybe_save(st(1), 1) is False, "salvou antes do intervalo")
        now[0] = 10.0
        built = []
        check(ck.maybe_save(lambda: built.append(1) or st(2), 2) is True and built == [1], "não salvou depois do intervalo")
        now[0] = 11.0
        check(ck.maybe_save(lambda: built.append(2) or st(3), 3) is False and built == [1],
              "montou o estado sem precisar salvar")
        got = ck.load()
        check(got is not None and got[1] == 2 and float(got[0]["w"][0, 0]) == 2.0, f"recuperou errado: {got}")
        # Reserva: keep=2 deixa dois arquivos, e nenhum temporário.
        ck.save(st(5), 5)
        ck.save(st(6), 6)
        names = sorted(os.listdir(tmp))
        check(names == ["ckpt-000000000005.ckpt", "ckpt-000000000006.ckpt"], f"arquivos: {names}")
        # Arquivo mais novo cortado (queda no meio da gravação de um disco sem a troca atômica): vale o anterior.
        newest = os.path.join(tmp, names[-1])
        size = os.path.getsize(newest)
        with open(newest, "r+b") as f:
            f.truncate(size - 7)
        got = ck.load()
        check(got is not None and got[1] == 5 and float(got[0]["w"][0, 0]) == 5.0, f"não caiu para a reserva: {got and got[1]}")
        # Um byte trocado no meio: a soma pega.
        with open(os.path.join(tmp, names[0]), "r+b") as f:
            f.seek(40)
            b = f.read(1)
            f.seek(40)
            f.write(bytes([b[0] ^ 0xFF]))
        check(ck.load() is None, "aceitou arquivos corrompidos")
        # Arquivo só com a soma do conteúdo vazio (a soma "confere"): tem de ser pulado, não quebrar a recuperação.
        import hashlib
        with open(os.path.join(tmp, "ckpt-000000000099.ckpt"), "wb") as f:
            f.write(hashlib.sha256(b"").digest())
        check(ck.load() is None, "aceitou um arquivo sem conteúdo")
        os.unlink(os.path.join(tmp, "ckpt-000000000099.ckpt"))
        # Custo: um salvamento que demorou 2 s empurra o próximo para 40 s depois (5%), mesmo com every_s=10.
        slow = Checkpointer(os.path.join(tmp, "slow"), every_s=10, clock=lambda: now[0])
        slow.maybe_save(st(0))

        def slow_dump(f, state):
            now[0] += 2.0
            np.savez(f, **state)

        slow._dump = slow_dump
        now[0] += 10
        check(slow.maybe_save(st(1)) is True, "não salvou")
        now[0] += 39
        check(slow.maybe_save(st(2)) is False, "passou de 5% do tempo salvando")
        now[0] += 1.5
        check(slow.maybe_save(st(3)) is True, "não salvou depois do intervalo esticado")
        # Erro dentro do trecho protegido: salva o estado do momento e o erro continua subindo.
        ck2 = Checkpointer(os.path.join(tmp, "w"), every_s=3600)
        cur = {"step": 0}
        try:
            with ck2.watching(lambda: (st(cur["step"]), cur["step"])):
                for cur["step"] in range(1, 8):
                    if cur["step"] == 4:
                        raise ConnectionError("dispositivo perdido")
        except ConnectionError:
            pass
        else:
            check(False, "o erro foi engolido")
        got = ck2.load()
        check(got is not None and got[1] == 4, f"não salvou no erro: {got and got[1]}")
        # SIGTERM (o que o sistema manda ao desligar): salva e sai.
        ck3 = Checkpointer(os.path.join(tmp, "t"), every_s=3600)
        before = signal.getsignal(signal.SIGTERM)
        try:
            with ck3.watching(lambda: (st(9), 9)):
                os.kill(os.getpid(), signal.SIGTERM)
                for _ in range(200):  # o sinal chega entre instruções; espera o evento, com teto
                    time.sleep(0.01)
            check(False, "o SIGTERM não interrompeu o trecho")
        except SystemExit as e:
            check(e.code == 128 + signal.SIGTERM, f"código de saída {e.code}")
        got = ck3.load()
        check(got is not None and got[1] == 9, "não salvou no SIGTERM")
        check(signal.getsignal(signal.SIGTERM) is before, "não devolveu o tratador de SIGTERM")
        # Funções próprias (o caso do PyTorch): dump/load quaisquer.
        ck4 = Checkpointer(os.path.join(tmp, "c"), dump=lambda f, s: f.write(repr(s).encode()),
                           load=lambda f: eval(f.read().decode()))  # noqa: S307 - dado do próprio teste
        ck4.save({"a": 1}, 3)
        check(ck4.load() == ({"a": 1}, 3), "dump/load próprios")
        raises(ValueError, lambda: Checkpointer(tmp, keep=0), "keep=0")
        raises(ValueError, lambda: Checkpointer(tmp, name="a/b"), "nome com barra")
        raises(ValueError, lambda: Checkpointer(tmp, dump=lambda f, s: None), "dump sem load")


def case_config():
    from roda import config

    with tempfile.TemporaryDirectory() as tmp:
        cfg = os.path.join(tmp, "roda", "config.toml")
        os.makedirs(os.path.dirname(cfg))
        env = {"XDG_CONFIG_HOME": tmp}
        # Sem nada: padrão.
        s = config.load(env=env)
        check(s.remotes == () and s.key_file == "roda.key" and s.timeout_ms == 0, f"padrão errado: {s}")
        check(set(s.sources.values()) == {"padrão"} and s.file is None, f"origem do padrão: {s.sources}")
        # Arquivo: vale, e a chave relativa é relativa à pasta do arquivo (não à pasta atual).
        with open(cfg, "w") as f:
            f.write('remotes = ["10.0.0.5:7700", "10.0.0.6"]\nkey_file = "k.key"\ntimeout_ms = 1500\n')
        s = config.load(env=env)
        check(s.remotes == ("10.0.0.5:7700", "10.0.0.6") and s.timeout_ms == 1500, f"arquivo: {s}")
        check(s.key_file == os.path.join(tmp, "roda", "k.key"), f"chave relativa ao arquivo: {s.key_file}")
        check(s.sources == {"remotes": "arquivo", "key_file": "arquivo", "timeout_ms": "arquivo"} and s.file == cfg, f"{s}")
        # Ambiente vence o arquivo; RODA_REMOTES vazio = nenhum servidor (e não "use o arquivo").
        e2 = dict(env, RODA_REMOTES="a:1, b:2", RODA_KEY_FILE="/x.key", RODA_TIMEOUT_MS="900")
        s = config.load(env=e2)
        check(s.remotes == ("a:1", "b:2") and s.key_file == "/x.key" and s.timeout_ms == 900, f"ambiente: {s}")
        check(set(s.sources.values()) == {"ambiente"}, f"origem do ambiente: {s.sources}")
        check(config.load(env=dict(env, RODA_REMOTES="")).remotes == (), "RODA_REMOTES vazio não zerou")
        # Argumento vence tudo; remotes=[] = nenhum.
        s = config.load(remotes=[], key_file="/y.key", timeout_ms=0, env=e2)
        check(s.remotes == () and s.key_file == "/y.key" and s.timeout_ms == 0, f"argumento: {s}")
        # RODA_CONFIG aponta outro arquivo.
        other = os.path.join(tmp, "outro.toml")
        with open(other, "w") as f:
            f.write('remotes = ["z:3"]\n')
        check(config.load(env=dict(env, RODA_CONFIG=other)).remotes == ("z:3",), "RODA_CONFIG ignorado")
        # Erros nunca passam calados.
        for content, what in (('remotes = "a:1"\n', "remotes não é lista"), ('remote = ["a:1"]\n', "chave desconhecida"),
                              ('timeout_ms = 10\n', "prazo fora da faixa"), ('remotes = [\n', "TOML quebrado")):
            with open(cfg, "w") as f:
                f.write(content)
            raises(ValueError, lambda: config.load(env=env), what)
        os.unlink(cfg)
        raises(ValueError, lambda: config.load(env=dict(env, RODA_TIMEOUT_MS="abc")), "RODA_TIMEOUT_MS inválido")
        # O Context usa a configuração: um servidor no arquivo vira dispositivo remoto, sem nenhum argumento.
        proc, port, key = start_server(tmp)
        try:
            with open(cfg, "w") as f:
                f.write(f'remotes = ["127.0.0.1:{port}"]\nkey_file = "{key}"\n')
            old = {k: os.environ.get(k) for k in ("XDG_CONFIG_HOME", "RODA_REMOTES", "RODA_KEY_FILE", "RODA_CONFIG")}
            os.environ["XDG_CONFIG_HOME"] = tmp
            for k in ("RODA_REMOTES", "RODA_KEY_FILE", "RODA_CONFIG"):
                os.environ.pop(k, None)
            try:
                with roda.Context() as ctx:
                    check(any(d.backend == "remote" for d in ctx.devices), f"o arquivo não trouxe o remoto: {[d.id for d in ctx.devices]}")
                    check(ctx.settings.sources["remotes"] == "arquivo", f"origem: {ctx.settings.sources}")
                with roda.Context(remotes=[]) as ctx:
                    check(not any(d.backend == "remote" for d in ctx.devices), "remotes=[] não ignorou o arquivo")
                # python -m roda: mostra a origem e o remoto, e sai 0.
                out = subprocess.run([sys.executable, "-m", "roda"], capture_output=True, text=True,
                                     env=dict(os.environ, PYTHONPATH=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "python")))
                check(out.returncode == 0 and "[arquivo]" in out.stdout and "remote:" in out.stdout,
                      f"python -m roda: rc={out.returncode} {out.stdout} {out.stderr}")
                bad = subprocess.run([sys.executable, "-m", "roda", "--bogus"], capture_output=True, text=True,
                                     env=dict(os.environ, PYTHONPATH=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "python")))
                check(bad.returncode == 2, f"python -m roda --bogus saiu com {bad.returncode}")
            finally:
                for k, v in old.items():
                    if v is None:
                        os.environ.pop(k, None)
                    else:
                        os.environ[k] = v
        finally:
            proc.terminate()
            proc.wait(timeout=20)


cases = {"config": case_config, "checkpoint": case_checkpoint, "numpy": case_numpy, "remote": case_remote, "torch": case_torch, "tf": case_tf}
if case not in cases:
    print(f"python_test: caso desconhecido: {case}", file=sys.stderr)
    sys.exit(2)
cases[case]()
if failures:
    print(f"python_test {case}: {failures} falha(s)", file=sys.stderr)
    sys.exit(1)
print(f"python_test {case}: ok")

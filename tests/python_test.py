#!/usr/bin/env python3
"""Testes do módulo Python do RODA (D-021).

Uso: tests/python_test.py <caso> <libroda.so> <binário roda>
  numpy   matmul/bmm/linear contra o NumPy, formas, erros e relatório
  remote  sobe um `roda serve` em loopback e confere que um dispositivo remoto calcula certo
  torch   adaptador do PyTorch: matmul, Linear e offload_linears contra o próprio PyTorch
  tf      adaptador do TensorFlow: matmul e Dense contra o próprio TensorFlow
  checkpoint  salvamento automático: atômico, soma conferida, intervalo, reserva, erro e SIGTERM
  half    meia precisão (D-026) no Context: fp16 por arrays, bf16 por bits, formas, erros e o filtro de capacidade
  half_remote     o mesmo num dispositivo remoto (um roda serve em loopback)
  half_ml_dtypes  bfloat16 em arrays do NumPy; pulado (77) sem o pacote ml_dtypes
  resident  tensor residente (D-033): mesmo resultado, um envio por dispositivo (também num remoto em loopback), cópia
          dos dados, tipos, donos e erros
  model   modelo residente (D-035): o MLP inteiro contra um oráculo em NumPy (float64), um envio por dispositivo (também
          num remoto em loopback), formas, cópia dos dados, donos e erros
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
    raises(roda.RodaError, lambda: roda.Context(remotes=[], reconnect_s=3601), "janela de reconexão fora da faixa (D-022)")
    raises(roda.RodaError, lambda: roda.Context(remotes=[], reconnect_s=-1), "janela de reconexão negativa")
    # política da fila (D-014): padrão pull; cost_aware chega ao runtime (lido da biblioteca); nome desconhecido é erro antes de abrir nada
    with roda.Context(remotes=[]) as pctx:
        check(pctx.policy == "pull", "política padrão é pull")
    with roda.Context(remotes=[], policy="cost_aware") as pctx:
        check(pctx.policy == "cost_aware", "policy='cost_aware' chega ao runtime")
        a = np.ones((8, 8), dtype=np.float32)
        check(np.allclose(pctx.matmul(a, a), a @ a), "matmul com cost_aware dá o mesmo resultado")
    raises(ValueError, lambda: roda.Context(remotes=[], policy="fifo"), "política desconhecida")
    raises(ValueError, lambda: roda.Context(remotes=[], policy=""), "política vazia")
    pclosed = roda.Context(remotes=[])
    pclosed.close()
    raises(ValueError, lambda: pclosed.policy, "policy num contexto fechado")
    with roda.Context(remotes=[], reconnect_s=5):  # aceita (sem servidor: só não tem o que reconectar)
        pass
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


def case_resident():
    rng = np.random.default_rng(33)
    a = rng.standard_normal((21, 12), dtype=np.float32)
    a2 = rng.standard_normal((21, 12), dtype=np.float32)
    b = rng.standard_normal((12, 9), dtype=np.float32)
    b_original = b.copy()
    cpu = ["cpu:0"]
    with roda.Context(remotes=[]) as ctx:
        t = ctx.tensor(b)
        check(t.shape == (12, 9) and t.dtype == "float32" and t.uploads == 0 and not t.closed, f"tensor novo: {t!r}")
        b[:] = 77.0  # o tensor guarda a cópia dele
        want = ctx.matmul(a, b_original, only=cpu)
        got = ctx.matmul(a, t, only=cpu)
        check(np.array_equal(got, want), "tensor residente: resultado diferente da matmul comum no mesmo dispositivo")
        close(got, a @ b_original, "tensor residente contra o NumPy")
        check(t.uploads == 1, f"depois da primeira conta: uploads={t.uploads}")
        for x in (a2, a, a2):
            close(ctx.matmul(x, t, only=cpu, parts=3), x @ b_original, "tensor residente, outra entrada")
        check(t.uploads == 1, f"quatro contas no mesmo dispositivo: uploads={t.uploads} (esperado 1)")
        check([s.id for s in ctx.last_shares] == cpu and ctx.last_shares[0].rows == 21, f"relatório: {ctx.last_shares}")
        # Formas: dimensões da frente e vetor.
        lead = rng.standard_normal((2, 3, 12), dtype=np.float32)
        check(ctx.matmul(lead, t, only=cpu).shape == (2, 3, 9), "dimensões da frente")
        # Lote com B compartilhada (a pendência "batch_matmul com B residente"): é a mesma conta, linha a linha, de cada item contra a mesma B.
        shared = ctx.matmul(lead, t, only=cpu)
        for i in range(lead.shape[0]):
            check(np.array_equal(shared[i], ctx.matmul(lead[i], t, only=cpu)), f"lote com B residente: item {i} difere da conta avulsa")
        close(shared, lead @ b_original, "lote com B residente contra o NumPy")
        check(ctx.matmul(a[0], t, only=cpu).shape == (9,), "vetor")
        close(ctx.matmul(a.astype(np.float64), t, only=cpu), a @ b_original, "a em float64 vira float32")
        # Todos os dispositivos: um envio por dispositivo que trabalhou, e nenhum a mais ao repetir.
        seen = set(cpu)
        for _ in range(3):
            close(ctx.matmul(a, t, parts=21), a @ b_original, "todos os dispositivos")
            seen |= {s.id for s in ctx.last_shares}
            check(t.uploads == len(seen), f"uploads={t.uploads}, dispositivos que trabalharam={sorted(seen)}")
        # Tensor emprestado (D-071): sem cópia, então mudar b ANTES da primeira conta muda o tensor; uma cópia não mudaria.
        bb = b_original.copy()
        with ctx.tensor(bb, borrow=True) as view, ctx.tensor(bb) as copy:
            bb += 1.0
            close(ctx.matmul(a, view, only=cpu), a @ bb, "tensor emprestado vê a mudança")
            check(not np.allclose(ctx.matmul(a, copy, only=cpu), a @ bb, atol=1e-3), "a cópia não deveria ter visto a mudança")
        raises(ValueError, lambda: ctx.tensor(b_original.astype(np.float64), borrow=True), "borrow com conversão de tipo")
        raises(ValueError, lambda: ctx.tensor(np.asfortranarray(b_original), borrow=True), "borrow com array que precisa de cópia")
        raises(ValueError, lambda: ctx.tensor([[1.0, 2.0]], borrow=True), "borrow com lista")
        # Erros.
        raises(ValueError, lambda: ctx.tensor(np.zeros((2, 3, 4), np.float32)), "tensor 3-D")
        raises(ValueError, lambda: ctx.tensor(np.zeros((0, 3), np.float32)), "tensor vazio")
        raises(ValueError, lambda: ctx.tensor(b, dtype="int8"), "tipo não aceito")
        raises(ValueError, lambda: ctx.matmul(a[:, :5], t), "formas que não casam")
        raises(ValueError, lambda: ctx.matmul(a, t, dtype="float16"), "dtype diferente do tensor")
        raises(ValueError, lambda: ctx.matmul(a.astype(np.float16), t), "a em meia precisão com tensor float32")
        raises(ValueError, lambda: ctx.tensor_bits(b, "float16"), "tensor_bits com float32")
        raises(ValueError, lambda: ctx.tensor_bits(b.astype(np.float16).view(np.uint16), "float32"), "tensor_bits com dtype float32")
        with roda.Context(remotes=[]) as other:
            raises(ValueError, lambda: other.matmul(a, t), "tensor de outro contexto")
        # Meia precisão: por array e por bits; o tipo é o do tensor.
        ah, bh = a.astype(np.float16), b_original.astype(np.float16)
        th = ctx.tensor(bh)
        check(th.dtype == "float16", f"tipo do tensor fp16: {th.dtype}")
        wh = ctx.matmul(ah, bh, only=cpu)
        gh = ctx.matmul(ah, th, only=cpu)
        check(gh.dtype == np.float16 and np.array_equal(gh.view(np.uint16), wh.view(np.uint16)), "fp16 residente: não bate bit a bit")
        raises(ValueError, lambda: ctx.matmul(a, th), "a float32 com tensor fp16, sem dtype")
        check(np.array_equal(ctx.matmul(a, th, dtype="float16", only=cpu).view(np.uint16), wh.view(np.uint16)), "dtype= converte a")
        tb = ctx.tensor_bits(bh.view(np.uint16), "bfloat16")
        bits = ctx.matmul_bits(ah.view(np.uint16), tb, "bfloat16", only=cpu)
        check(np.array_equal(bits, ctx.matmul_bits(ah.view(np.uint16), bh.view(np.uint16), "bfloat16", only=cpu)), "bf16 por bits residente")
        raises(ValueError, lambda: ctx.matmul_bits(ah.view(np.uint16), tb, "float16"), "matmul_bits com tipo diferente do tensor")
        check(th.uploads == 1 and tb.uploads == 1, f"meia precisão: uploads {th.uploads} {tb.uploads}")
        # Fechar: devolve a memória e o tensor deixa de servir; fechar de novo não faz nada.
        t.close()
        t.close()
        check(t.closed and t.uploads == 0, "tensor fechado")
        raises(ValueError, lambda: ctx.matmul(a, t), "tensor fechado numa conta")
        with ctx.tensor(b_original) as scoped:
            close(ctx.matmul(a, scoped, only=cpu), a @ b_original, "tensor em with")
        check(scoped.closed, "with não fechou o tensor")
        survivor = ctx.tensor(b_original)
        close(ctx.matmul(a, survivor, only=cpu), a @ b_original, "tensor antes de fechar o contexto")
    # O contexto fechou primeiro: o tensor fica inválido e ainda pode ser fechado (a ordem do coletor do Python).
    check(survivor.closed and survivor.uploads == 0, "tensor de contexto fechado devia estar inválido")
    survivor.close()
    raises(ValueError, lambda: ctx.tensor(b_original), "tensor em contexto fechado")

    # Num dispositivo remoto: os pesos atravessam a rede uma vez, não a cada chamada.
    with tempfile.TemporaryDirectory() as tmp:
        proc, port, key = start_server(tmp)
        try:
            with roda.Context(remotes=[f"127.0.0.1:{port}"], key_file=key) as ctx:
                remote = [d.id for d in ctx.devices if d.backend == "remote" and d.has_gemm]
                check(len(remote) >= 1, f"nenhum dispositivo remoto: {[d.id for d in ctx.devices]}")
                if remote:
                    t = ctx.tensor(b_original)
                    for x in (a, a2, a):
                        close(ctx.matmul(x, t, only=remote[:1], parts=4), x @ b_original, "tensor residente no remoto")
                    check(t.uploads == 1, f"remoto: uploads={t.uploads} depois de 3 contas (esperado 1)")
                    check([s.id for s in ctx.last_shares] == remote[:1], f"remoto: {ctx.last_shares}")
        finally:
            proc.terminate()
            proc.wait(timeout=20)


def mlp_reference(layers, x):
    """Oráculo independente: o MLP em float64 no NumPy (camadas como em Context.model)."""
    h = np.asarray(x, dtype=np.float64)
    for w, b, act in layers:
        h = h @ np.asarray(w, dtype=np.float64)
        if b is not None:
            h = h + np.asarray(b, dtype=np.float64)
        if act == "relu":
            h = np.where(h < 0, 0.0, h)
        elif act == "sigmoid":
            h = 1.0 / (1.0 + np.exp(-h))
        elif act == "gelu":  # a aproximação da tangente hiperbólica (D-076), na forma clássica
            h = 0.5 * h * (1.0 + np.tanh(np.sqrt(2.0 / np.pi) * (h + 0.044715 * h ** 3)))
    return h


def case_model():
    rng = np.random.default_rng(35)
    widths = [10, 16, 12, 5]
    layers = []
    for i in range(3):
        w = rng.standard_normal((widths[i], widths[i + 1]), dtype=np.float32) * 0.4
        b = None if i == 1 else rng.standard_normal(widths[i + 1], dtype=np.float32) * 0.3
        layers.append((w, b, "relu" if i < 2 else None))
    x = rng.standard_normal((23, 10), dtype=np.float32)
    x2 = rng.standard_normal((23, 10), dtype=np.float32)
    original = [(w.copy(), None if b is None else b.copy(), a) for w, b, a in layers]
    want, want2 = mlp_reference(original, x), mlp_reference(original, x2)
    hidden = x.astype(np.float64) @ original[0][0] + original[0][1]
    check((hidden < 0).any() and (hidden > 0).any(), "o caso não exercita a ReLU (nada cortado ou tudo cortado)")
    cpu = ["cpu:0"]

    def near(got, ref, what):
        err = float(np.max(np.abs(got.astype(np.float64) - ref))) if got.shape == ref.shape else float("inf")
        check(got.dtype == np.float32 and err <= 1e-4 * max(1.0, float(np.max(np.abs(ref)))), f"{what}: erro {err}")

    # Sigmoide e GELU (D-076): o modelo inteiro contra o NumPy, em todos os dispositivos.
    with roda.Context(remotes=[]) as ctx:
        smooth = [(layers[0][0], layers[0][1], "gelu"), (layers[1][0], layers[1][1], "sigmoid"), (layers[2][0], layers[2][1], None)]
        with ctx.model(smooth) as sm:
            near(sm.forward(x), mlp_reference(smooth, x), "modelo com GELU e sigmoide")
        with ctx.layered_model(smooth) as sm:
            near(sm.forward(x), mlp_reference(smooth, x), "modelo por camadas com GELU e sigmoide")

    with roda.Context(remotes=[]) as ctx:
        check(any(d.id == "cpu:0" and d.has_dense for d in ctx.devices), f"cpu:0 sem has_dense: {ctx.devices}")
        model = ctx.model(layers)
        check(model.widths == (10, 16, 12, 5) and model.uploads == 0 and not model.closed, f"modelo novo: {model!r}")
        for w, b, _ in layers:  # o modelo guarda a cópia dele
            w[:] = 99.0
            if b is not None:
                b[:] = -99.0
        near(model.forward(x, only=cpu), want, "forward no cpu:0")
        check(model.uploads == 1, f"depois do primeiro forward: uploads={model.uploads}")
        for xx, ww in ((x2, want2), (x, want), (x2, want2)):
            near(model(xx, only=cpu, parts=4), ww, "forward com outra entrada, 4 blocos")
        check(model.uploads == 1, f"quatro chamadas no mesmo dispositivo: uploads={model.uploads} (esperado 1)")
        check([s.id for s in ctx.last_shares] == cpu and ctx.last_shares[0].rows == 23
              and ctx.last_shares[0].tasks == 4, f"relatório: {ctx.last_shares}")
        # Formas: dimensões da frente, vetor e outro tipo numérico.
        lead = rng.standard_normal((2, 3, 10), dtype=np.float32)
        got = model.forward(lead, only=cpu)
        check(got.shape == (2, 3, 5), f"dimensões da frente: {got.shape}")
        near(got.reshape(6, 5), mlp_reference(original, lead.reshape(6, 10)), "dimensões da frente")
        check(model.forward(x[0], only=cpu).shape == (5,), "vetor")
        near(model.forward(x.astype(np.float64), only=cpu), want, "x em float64 vira float32")
        # Todos os dispositivos: um envio por dispositivo que trabalhou, e nenhum a mais ao repetir.
        seen = set(cpu)
        for _ in range(3):
            near(model.forward(x, parts=23), want, "todos os dispositivos")
            seen |= {s.id for s in ctx.last_shares}
            check(model.uploads == len(seen), f"uploads={model.uploads}, dispositivos que trabalharam={sorted(seen)}")
        # Erros de criação.
        w0, b0 = original[0][0], original[0][1]
        raises(ValueError, lambda: ctx.model([]), "modelo sem camadas")
        raises(ValueError, lambda: ctx.model([(w0, b0, "relu")] * 257), "camadas demais")
        raises(ValueError, lambda: ctx.model([(w0, b0)]), "camada que não é tupla de 3")
        raises(ValueError, lambda: ctx.model([(w0.ravel(), b0, None)]), "pesos 1-D")
        raises(ValueError, lambda: ctx.model([(w0, b0[:-1], None)]), "viés curto")
        raises(ValueError, lambda: ctx.model([(w0, b0, "swish")]), "ativação desconhecida")
        raises(ValueError, lambda: ctx.model([(w0, b0, "relu"), (original[2][0], None, None)]), "camadas que não encaixam")
        # Erros de forward.
        raises(ValueError, lambda: model.forward(x[:, :9]), "largura errada")
        raises(ValueError, lambda: model.forward(np.zeros((0, 10), np.float32)), "lote vazio")
        try:
            model.forward(x, only=["nope:3"])
            check(False, "id desconhecido em only deveria falhar")
        except roda.RodaError as e:
            check(e.status_name == "invalid_argument", f"id desconhecido: {e}")
        with roda.Context(remotes=[]) as other:
            raises(ValueError, lambda: other._model_forward(model, x, 0, False, None, 0), "modelo de outro contexto")
        # Fechar: devolve a memória, o modelo deixa de servir; fechar de novo não faz nada.
        model.close()
        model.close()
        check(model.closed and model.uploads == 0, "modelo fechado")
        raises(ValueError, lambda: model.forward(x), "modelo fechado num forward")
        with ctx.model(original) as scoped:
            near(scoped(x, only=cpu), want, "modelo em with")
        check(scoped.closed, "with não fechou o modelo")
        survivor = ctx.model(original)
        near(survivor(x, only=cpu), want, "modelo antes de fechar o contexto")
    # O contexto fechou primeiro: o modelo fica inválido e ainda pode ser fechado (a ordem do coletor do Python).
    check(survivor.closed and survivor.uploads == 0, "modelo de contexto fechado devia estar inválido")
    survivor.close()
    raises(ValueError, lambda: ctx.model(original), "modelo em contexto fechado")

    # Num dispositivo remoto: o modelo atravessa a rede uma vez; depois, só a entrada e a saída.
    with tempfile.TemporaryDirectory() as tmp:
        proc, port, key = start_server(tmp)
        try:
            with roda.Context(remotes=[f"127.0.0.1:{port}"], key_file=key) as ctx:
                remote = [d.id for d in ctx.devices if d.backend == "remote" and d.has_dense]
                check(len(remote) >= 1, f"nenhum remoto com has_dense: {[(d.id, d.has_dense) for d in ctx.devices]}")
                if remote:
                    with ctx.model(original) as rm:
                        for xx, ww in ((x, want), (x2, want2), (x, want)):
                            near(rm(xx, only=remote[:1], parts=4), ww, "modelo no remoto")
                        check(rm.uploads == 1, f"remoto: uploads={rm.uploads} depois de 3 chamadas (esperado 1)")
                        check([s.id for s in ctx.last_shares] == remote[:1], f"remoto: {ctx.last_shares}")
        finally:
            proc.terminate()
            proc.wait(timeout=20)


def case_layered():
    rng = np.random.default_rng(46)
    widths = [10, 16, 12, 5]
    layers = []
    for i in range(3):
        w = rng.standard_normal((widths[i], widths[i + 1]), dtype=np.float32) * 0.4
        b = None if i == 1 else rng.standard_normal(widths[i + 1], dtype=np.float32) * 0.3
        layers.append((w, b, "relu" if i < 2 else None))
    x = rng.standard_normal((23, 10), dtype=np.float32)
    original = [(w.copy(), None if b is None else b.copy(), a) for w, b, a in layers]
    want = mlp_reference(original, x)
    cpu = ["cpu:0"]

    def near(got, ref, what):
        err = float(np.max(np.abs(got.astype(np.float64) - ref))) if got.shape == ref.shape else float("inf")
        check(got.dtype == np.float32 and err <= 1e-4 * max(1.0, float(np.max(np.abs(ref)))), f"{what}: erro {err}")

    with roda.Context(remotes=[]) as ctx:
        model = ctx.layered_model(layers, only=cpu, micro_rows=8)
        check(model.widths == (10, 16, 12, 5) and model.uploads == 0 and model.replacements == 0 and model.resumed_rows == 0 and not model.closed, f"modelo novo: {model!r}")
        for w, b, _ in layers:  # o modelo guarda a cópia dele
            w[:] = 99.0
            if b is not None:
                b[:] = -99.0
        stages = model.stages
        check(len(stages) == 1 and stages[0].device == "cpu:0" and stages[0].first_layer == 0 and stages[0].layer_count == 3
              and stages[0].resident_bytes > 0, f"trechos: {stages}")
        near(model.forward(x), want, "forward")
        check(model.uploads == 1, f"uploads={model.uploads}")
        near(model(x, micro_batches=5), want, "forward com 5 micro-lotes")
        check(model.uploads == 1, f"o segundo forward não deve enviar de novo: uploads={model.uploads}")
        lead = rng.standard_normal((2, 3, 10), dtype=np.float32)
        got = model.forward(lead)
        check(got.shape == (2, 3, 5), f"dimensões da frente: {got.shape}")
        near(got.reshape(6, 5), mlp_reference(original, lead.reshape(6, 10)), "dimensões da frente")
        check(model.forward(x[0]).shape == (5,), "vetor")
        near(model.forward(x.astype(np.float64)), want, "x em float64 vira float32")
        # Todos os dispositivos e a medição de velocidade: o resultado é o mesmo.
        with ctx.layered_model(original, measure=True) as every:
            near(every(x), want, "todos os dispositivos, com medição")
            check(1 <= len(every.stages) <= 3 and sum(s.layer_count for s in every.stages) == 3, f"trechos: {every.stages}")
        # Erros de criação.
        w0, b0 = original[0][0], original[0][1]
        raises(ValueError, lambda: ctx.layered_model([]), "modelo sem camadas")
        raises(ValueError, lambda: ctx.layered_model([(w0, b0, "relu")] * 257), "camadas demais")
        raises(ValueError, lambda: ctx.layered_model([(w0, b0, "swish")]), "ativação desconhecida")
        raises(ValueError, lambda: ctx.layered_model([(w0, b0, "relu"), (original[2][0], None, None)]), "camadas que não encaixam")
        raises(ValueError, lambda: ctx.layered_model(original, micro_rows=-1), "micro_rows negativo")
        raises(ValueError, lambda: ctx.layered_model(original, micro_rows=(1 << 24) + 1), "micro_rows grande demais")
        raises(ValueError, lambda: ctx.layered_model(original, only=[]), "only vazio")
        try:
            ctx.layered_model(original, only=["nope:3"])
            check(False, "id desconhecido em only deveria falhar")
        except roda.RodaError as e:
            check("does not exist" in str(e), f"id desconhecido: {e}")
        # readmit_interval_ms (D-075): como readmit_every.
        check(model.readmit_interval_ms == 0, "readmit_interval_ms começa em 0")
        model.readmit_interval_ms = 250
        check(model.readmit_interval_ms == 250, "readmit_interval_ms atribuído")
        near(model.forward(x), want, "forward com readmit_interval_ms ligado e nada excluído")
        model.readmit_interval_ms = 0
        raises(ValueError, lambda: setattr(model, "readmit_interval_ms", -1), "readmit_interval_ms negativo")
        raises(ValueError, lambda: setattr(model, "readmit_interval_ms", 1 << 64), "readmit_interval_ms grande demais")
        # readmit_every (D-073): 0 de saída; o que se atribui volta; faixa; modelo fechado.
        check(model.readmit_every == 0, "readmit_every começa em 0")
        model.readmit_every = 5
        check(model.readmit_every == 5, "readmit_every atribuído")
        near(model.forward(x), want, "forward com readmit_every ligado e nada excluído")
        model.readmit_every = 0
        raises(ValueError, lambda: setattr(model, "readmit_every", -1), "readmit_every negativo")
        raises(ValueError, lambda: setattr(model, "readmit_every", 1 << 64), "readmit_every grande demais")
        # readmit (D-067): sem excluído nada muda; modelo fechado é erro.
        check(model.readmit() == 0 and model.replacements == 0 and len(model.stages) == 1, "readmit sem excluídos devolve 0")
        near(model.forward(x), want, "forward depois de readmit")
        with ctx.layered_model(original, only=cpu) as closing:
            closing.close()
            raises(ValueError, closing.readmit, "readmit de modelo fechado")
            raises(ValueError, lambda: setattr(closing, "readmit_every", 1), "readmit_every de modelo fechado")
            check(closing.readmit_every == 0, "readmit_every de modelo fechado lê 0")
            raises(ValueError, lambda: setattr(closing, "readmit_interval_ms", 1), "readmit_interval_ms de modelo fechado")
            check(closing.readmit_interval_ms == 0, "readmit_interval_ms de modelo fechado lê 0")
        # Erros de forward.
        raises(ValueError, lambda: model.forward(x[:, :9]), "largura errada")
        raises(ValueError, lambda: model.forward(np.zeros((0, 10), np.float32)), "lote vazio")
        raises(ValueError, lambda: model.forward(x, micro_batches=-1), "micro_batches negativo")
        with roda.Context(remotes=[]) as other:
            raises(ValueError, lambda: other._layered_forward(model, x, 0), "modelo de outro contexto")
        model.close()
        model.close()
        check(model.closed and model.uploads == 0 and model.stages == [], "modelo fechado")
        raises(ValueError, lambda: model.forward(x), "modelo fechado num forward")
        survivor = ctx.layered_model(original, only=cpu)
        near(survivor(x), want, "modelo antes de fechar o contexto")
    check(survivor.closed and survivor.uploads == 0, "modelo de contexto fechado devia estar inválido")
    survivor.close()
    raises(ValueError, lambda: ctx.layered_model(original), "modelo em contexto fechado")

    # Num dispositivo remoto: e o servidor cai. Sem outro dispositivo no corte, o forward levanta device_lost explicando (a refeitura com sobra está nos testes de C++).
    with tempfile.TemporaryDirectory() as tmp:
        proc, port, key = start_server(tmp)
        try:
            with roda.Context(remotes=[f"127.0.0.1:{port}"], key_file=key) as ctx:
                remote = [d.id for d in ctx.devices if d.backend == "remote" and d.has_dense]
                check(len(remote) >= 1, f"nenhum remoto com has_dense: {[(d.id, d.has_dense) for d in ctx.devices]}")
                if remote:
                    with ctx.layered_model(original, only=remote[:1]) as rm:
                        near(rm(x), want, "modelo no remoto")
                        check([s.device for s in rm.stages] == remote[:1], f"trechos: {rm.stages}")
                        proc.terminate()
                        proc.wait(timeout=20)
                        try:
                            rm(x)
                            check(False, "com o servidor fora o forward deveria falhar")
                        except roda.RodaError as e:
                            check(e.status_name == "device_lost" and "was lost" in str(e), f"servidor caiu: {e!r}")
                        check(rm.replacements == 0, f"sem sobra, nada foi refeito: replacements={rm.replacements}")
        finally:
            if proc.poll() is None:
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

        # Meia precisão (D-026): fp16 e bf16, com o mesmo tipo nos dois operandos.
        for dt, rtol, model_tol in ((torch.float16, 2e-3, 2e-2), (torch.bfloat16, 1.6e-2, 6e-2)):
            torch.manual_seed(9)
            ah, bh = torch.randn(30, 24).to(dt), torch.randn(24, 18).to(dt)
            yh = rt.matmul(ctx, ah, bh, parts=3)
            ref = ah.double() @ bh.double()
            check(yh.dtype == dt and yh.shape == (30, 18) and not yh.requires_grad, f"{dt}: tipo/forma/grad {yh.dtype} {yh.shape}")
            check(torch.allclose(yh.double(), ref, rtol=rtol, atol=2e-3), f"{dt}: matmul erro máx {float((yh.double() - ref).abs().max())}")
            raises(ValueError, lambda: rt.matmul(ctx, ah, torch.randn(24, 18)), f"{dt} com float32 misturados")
            lead = torch.randn(3, 5, 24).to(dt)  # dimensões da frente
            check(rt.matmul(ctx, lead, bh).shape == (3, 5, 18), f"{dt}: dimensões da frente")
            hm = torch.nn.Sequential(torch.nn.Linear(64, 96), torch.nn.ReLU(), torch.nn.Linear(96, 16)).to(dt)
            xh = torch.randn(40, 64).to(dt)
            with torch.no_grad():
                want_h = hm(xh)
            check(rt.offload_linears(hm, ctx) == 2, f"{dt}: camadas trocadas")
            with torch.no_grad():
                got_h = hm(xh)
            check(got_h.dtype == dt and torch.allclose(got_h.float(), want_h.float(), rtol=model_tol, atol=model_tol),
                  f"{dt}: modelo erro máx {float((got_h.float() - want_h.float()).abs().max())}")
            check(sum(sh.rows for sh in ctx.last_shares) == 40, f"{dt}: última camada: {ctx.last_shares}")
            # Pesos em um tipo e entrada em outro: erro claro, não uma conversão calada.
            mixed = torch.nn.Sequential(torch.nn.Linear(8, 4))
            rt.offload_linears(mixed, ctx)
            raises(ValueError, lambda: mixed(torch.randn(2, 8).to(dt)), f"{dt}: entrada em meia precisão e pesos em float32")
            mixed_off = torch.nn.Sequential(torch.nn.Linear(8, 4))
            rt.offload_linears(mixed_off, ctx, resident=False)
            raises(ValueError, lambda: mixed_off(torch.randn(2, 8).to(dt)), f"{dt}: idem com resident=False")

        # Pesos residentes (D-033): sobem uma vez por dispositivo, e são refeitos quando os pesos mudam.
        torch.manual_seed(21)
        net = torch.nn.Sequential(torch.nn.Linear(32, 48), torch.nn.ReLU(), torch.nn.Linear(48, 8, bias=False))
        xr = torch.randn(17, 32)
        with torch.no_grad():
            want_r = net(xr)
        check(rt.offload_linears(net, ctx, only=["cpu:0"]) == 2, "residente: camadas trocadas")
        layers = [m for m in net if isinstance(m, rt.Linear)]
        check(all(l.resident and l._tensor is None for l in layers), "residente é o padrão e nada sobe antes da primeira chamada")
        with torch.no_grad():
            net(xr)
            kept = [l._tensor for l in layers]
            for _ in range(3):
                got_r = net(xr)
        check(torch.allclose(got_r, want_r, rtol=1e-3, atol=1e-4), f"residente: erro máx {float((got_r - want_r).abs().max())}")
        check(all(l._tensor is t for l, t in zip(layers, kept)), "residente: a camada recriou o tensor sem os pesos terem mudado")
        check([l._tensor.uploads for l in layers] == [1, 1], f"residente: uploads {[l._tensor.uploads for l in layers]} depois de 4 chamadas")
        first_tensor = layers[0]._tensor
        # Alteração no lugar (o que um passo de otimizador ou load_state_dict faz): a versão sobe e os pesos novos valem.
        with torch.no_grad():
            layers[0].inner.weight.mul_(-1.5)
            fresh = torch.nn.Linear(48, 8, bias=False)
            layers[1].inner.load_state_dict(fresh.state_dict())
            plain = torch.nn.Sequential(layers[0].inner, torch.nn.ReLU(), layers[1].inner)
            want_new = plain(xr)
            got_new = net(xr)
        check(torch.allclose(got_new, want_new, rtol=1e-3, atol=1e-4),
              f"pesos alterados no lugar: a camada usou os antigos (erro máx {float((got_new - want_new).abs().max())})")
        check(first_tensor.closed and layers[0]._tensor is not first_tensor and layers[0]._tensor.uploads == 1,
              "o tensor antigo devia ter sido fechado e um novo enviado")
        # Escrita por .data não mexe na versão: é o limite documentado, e refresh() resolve.
        with torch.no_grad():
            layers[0].inner.weight.data.copy_(torch.randn(48, 32))
            want_data = plain(xr)
            stale = net(xr)
            layers[0].refresh()
            got_data = net(xr)
        check(not torch.allclose(stale, want_data, rtol=1e-3, atol=1e-4), "escrita por .data: esperava o limite documentado (pesos antigos)")
        check(torch.allclose(got_data, want_data, rtol=1e-3, atol=1e-4), "refresh() não trouxe os pesos novos")
        # resident=False: o caminho antigo, sem tensor guardado.
        off = torch.nn.Sequential(torch.nn.Linear(32, 8))
        with torch.no_grad():
            want_off = off(xr)
        rt.offload_linears(off, ctx, resident=False, only=["cpu:0"])
        with torch.no_grad():
            got_off = off(xr)
        check(torch.allclose(got_off, want_off, rtol=1e-3, atol=1e-4) and off[0]._tensor is None, "resident=False")
        # Meia precisão residente: o tensor é do tipo da entrada, e trocar o tipo da entrada troca o tensor.
        hl = rt.Linear(ctx, torch.nn.Linear(16, 6).to(torch.float16), only=["cpu:0"])
        xh16 = torch.randn(5, 16).to(torch.float16)
        with torch.no_grad():
            ref16 = hl.inner(xh16)
            y16 = hl(xh16)
            y16b = hl(xh16)
        check(y16.dtype == torch.float16 and torch.allclose(y16.float(), ref16.float(), rtol=2e-2, atol=2e-2), "fp16 residente")
        check(torch.equal(y16, y16b) and hl._tensor.dtype == "float16" and hl._tensor.uploads == 1, "fp16 residente: uploads/tipo")

        # Modelo residente (D-035): um nn.Sequential de Linear/ReLU vira um roda.Model, contra o próprio PyTorch.
        mlp = torch.nn.Sequential(torch.nn.Linear(24, 40), torch.nn.ReLU(), torch.nn.Identity(),
                                  torch.nn.Linear(40, 16, bias=False), torch.nn.ReLU(), torch.nn.Linear(16, 6))
        xm = torch.randn(37, 24)
        with torch.no_grad():
            want_m = mlp(xm)
            hid = mlp[0](xm)
        check(bool((hid < 0).any()) and bool((hid > 0).any()), "ResidentMLP: a ReLU não corta nem deixa nada")
        rm = rt.ResidentMLP(ctx, mlp, only=["cpu:0"], parts=3)
        check(rm.model is None, "ResidentMLP: nada sobe antes da primeira chamada")
        with torch.no_grad():
            got_m = rm(xm)
            first_model = rm.model
            for _ in range(3):
                got_m = rm(xm)
        check(got_m.dtype == xm.dtype and torch.allclose(got_m, want_m, rtol=1e-3, atol=1e-4),
              f"ResidentMLP: erro máx {float((got_m - want_m).abs().max())}")
        check(rm.model is first_model and first_model.uploads == 1 and first_model.widths == (24, 40, 16, 6),
              f"ResidentMLP: uploads={first_model.uploads} widths={first_model.widths} (esperado 1 envio em 4 chamadas)")
        # Pesos alterados no lugar: o modelo antigo é fechado e um novo sobe.
        with torch.no_grad():
            mlp[0].weight.mul_(-1.5)
            mlp[5].bias.add_(0.25)
            want_new = mlp(xm)
            got_new = rm(xm)
        check(torch.allclose(got_new, want_new, rtol=1e-3, atol=1e-4),
              f"ResidentMLP com pesos novos: usou os antigos (erro máx {float((got_new - want_new).abs().max())})")
        check(first_model.closed and rm.model is not first_model and rm.model.uploads == 1, "ResidentMLP: modelo antigo não foi trocado")
        # Entrada em lote com dimensões na frente e em meia precisão (cálculo em float32, resultado no tipo da entrada).
        x3 = torch.randn(2, 5, 24)
        with torch.no_grad():
            check(torch.allclose(rm(x3), mlp(x3), rtol=1e-3, atol=1e-4) and rm(x3).shape == (2, 5, 6), "ResidentMLP: entrada (2, 5, 24)")
            check(rm(xm.to(torch.float16)).dtype == torch.float16, "ResidentMLP: o tipo da entrada volta")
        rm.refresh()
        check(rm.model is None, "refresh() devia descartar o modelo")
        # Recusas: módulo que não é MLP, ReLU solta, ReLU dupla, vazio.
        for bad in (torch.nn.Sequential(torch.nn.Linear(4, 4), torch.nn.Tanh()),
                    torch.nn.Sequential(torch.nn.ReLU(), torch.nn.Linear(4, 4)),
                    torch.nn.Sequential(torch.nn.Linear(4, 4), torch.nn.ReLU(), torch.nn.ReLU()),
                    torch.nn.Sequential(torch.nn.Identity())):
            raises(ValueError, lambda bad=bad: rt.ResidentMLP(ctx, bad), f"ResidentMLP devia recusar {bad}")
        # offload_sequentials: troca só o Sequential que é MLP, inclusive aninhado; o outro fica e é percorrido por dentro.
        net2 = torch.nn.Sequential(
            torch.nn.Sequential(torch.nn.Linear(12, 20), torch.nn.ReLU(), torch.nn.Linear(20, 8)),
            torch.nn.Tanh(),
            torch.nn.Sequential(torch.nn.Sequential(torch.nn.Linear(8, 8), torch.nn.ReLU()), torch.nn.Dropout(0.1)),
        ).eval()
        x2 = torch.randn(9, 12)
        with torch.no_grad():
            want2 = net2(x2)
        n = rt.offload_sequentials(net2, ctx, only=["cpu:0"])
        check(n == 2 and isinstance(net2[0], rt.ResidentMLP) and isinstance(net2[2][0], rt.ResidentMLP)
              and isinstance(net2[2], torch.nn.Sequential), f"offload_sequentials: trocou {n}: {net2}")
        with torch.no_grad():
            check(torch.allclose(net2(x2), want2, rtol=1e-3, atol=1e-4), "offload_sequentials: saída diferente da do PyTorch")
        check(rt.offload_sequentials(net2, ctx) == 0, "offload_sequentials: de novo não devia trocar nada")
        small = torch.nn.Sequential(torch.nn.Sequential(torch.nn.Linear(2, 2)))
        check(rt.offload_sequentials(small, ctx, min_weights=100) == 0, "offload_sequentials: min_weights")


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
        dense(x)  # constrói a camada
        dense.bias.assign(tf.random.normal((12,)))  # o viés do Keras começa em zero: somá-lo ou não daria o mesmo resultado
        want = dense(x)
        got = rtf.Dense(ctx, dense)(x)
        check(np.allclose(got.numpy(), want.numpy(), rtol=1e-4, atol=1e-4), "tf Dense")

        # Meia precisão (D-026): float16 e bfloat16.
        for dt, rtol, layer_tol in ((tf.float16, 2e-3, 2e-2), (tf.bfloat16, 1.6e-2, 6e-2)):
            ah, bh = tf.cast(tf.random.normal((30, 24)), dt), tf.cast(tf.random.normal((24, 18)), dt)
            yh = rtf.matmul(ctx, ah, bh, parts=3)
            ref = tf.matmul(tf.cast(ah, tf.float64), tf.cast(bh, tf.float64)).numpy()
            check(yh.dtype == dt and tuple(yh.shape) == (30, 18), f"{dt.name}: tipo/forma {yh.dtype} {yh.shape}")
            check(np.allclose(tf.cast(yh, tf.float64).numpy(), ref, rtol=rtol, atol=2e-3), f"{dt.name}: matmul")
            raises(ValueError, lambda: rtf.matmul(ctx, ah, tf.cast(bh, tf.float32)), f"{dt.name} com float32 misturados")
            dense_h = tf.keras.layers.Dense(12, activation="relu", dtype=dt.name)
            xh = tf.cast(tf.random.normal((20, 24)), dt)
            dense_h(xh)
            dense_h.bias.assign(tf.cast(tf.random.normal((12,)), dt))
            want_h = dense_h(xh)
            got_h = rtf.Dense(ctx, dense_h)(xh)
            check(got_h.dtype == dt and np.allclose(tf.cast(got_h, tf.float32).numpy(), tf.cast(want_h, tf.float32).numpy(),
                                                    rtol=layer_tol, atol=layer_tol), f"{dt.name}: Dense")

            @tf.function
            def graph_h(u, v):
                return rtf.matmul(ctx, u, v)

            check(np.allclose(tf.cast(graph_h(ah, bh), tf.float64).numpy(), ref, rtol=rtol, atol=2e-3), f"{dt.name}: em tf.function")


        # Modelo residente (D-035): pilha de Dense contra o próprio Keras; troca de pesos só vale depois de refresh().
        keras = tf.keras
        net = keras.Sequential([keras.Input((24,)), keras.layers.Dense(40, activation="relu"), keras.layers.Dense(16),
                                keras.layers.ReLU(), keras.layers.Dense(6, use_bias=False)])
        for d in net.layers:  # o viés do Keras começa em zero: sem isso, somá-lo ou não daria o mesmo resultado
            if isinstance(d, keras.layers.Dense) and d.use_bias:
                d.bias.assign(tf.random.normal(d.bias.shape))
        xm = tf.random.normal((37, 24))
        want_m = net(xm).numpy()
        pre = (xm @ net.layers[0].kernel + net.layers[0].bias).numpy()  # antes da ReLU
        check(bool((pre < 0).any()) and bool((pre > 0).any()), "tf ResidentMLP: a ReLU não corta nem deixa nada")
        rm = rtf.ResidentMLP(ctx, net, only=["cpu:0"], parts=3)
        check(rm.model is None, "tf ResidentMLP: nada sobe antes da primeira chamada")
        got_m = rm(xm).numpy()
        first = rm.model
        for _ in range(3):
            got_m = rm(xm).numpy()
        check(np.allclose(got_m, want_m, rtol=1e-3, atol=1e-4), f"tf ResidentMLP: erro máx {np.abs(got_m - want_m).max()}")
        check(rm.model is first and first.uploads == 1 and first.widths == (24, 40, 16, 6),
              f"tf ResidentMLP: uploads={first.uploads} widths={first.widths} (esperado 1 envio em 4 chamadas)")

        @tf.function
        def graph_m(u):
            return rm(u)

        check(np.allclose(graph_m(xm).numpy(), want_m, rtol=1e-3, atol=1e-4) and rm.model is first, "tf ResidentMLP em tf.function")
        x3 = tf.random.normal((2, 5, 24))
        check(np.allclose(rm(x3).numpy(), net(tf.reshape(x3, (10, 24))).numpy().reshape(2, 5, 6), rtol=1e-3, atol=1e-4) and tuple(rm(x3).shape) == (2, 5, 6), "tf ResidentMLP: entrada (2, 5, 24)")
        # O limite documentado: trocar os pesos não é percebido; refresh() traz os novos.
        net.layers[0].kernel.assign(net.layers[0].kernel * -1.5)
        want_new = net(xm).numpy()
        check(not np.allclose(want_new, want_m, atol=1e-3), "tf ResidentMLP: a troca de pesos não mudou a saída do Keras (teste inútil)")
        stale = rm(xm).numpy()
        check(np.allclose(stale, want_m, rtol=1e-3, atol=1e-4), "tf ResidentMLP: esperava o limite documentado (pesos antigos sem refresh)")
        rm.refresh()
        check(first.closed and rm.model is None, "tf ResidentMLP: refresh() devia fechar e descartar o modelo")
        fresh = rm(xm).numpy()
        check(np.allclose(fresh, want_new, rtol=1e-3, atol=1e-4) and rm.model.uploads == 1, "tf ResidentMLP: refresh() não trouxe os pesos novos")
        # Recusas.
        unbuilt = keras.Sequential([keras.layers.Dense(4)])
        for bad in (keras.Sequential([keras.Input((4,)), keras.layers.Dense(4, activation="tanh")]),
                    keras.Sequential([keras.Input((4,)), keras.layers.Dense(4, activation="softmax")]),
                    keras.Sequential([keras.Input((4,)), keras.layers.Dense(4), keras.layers.Dropout(0.1)]),
                    keras.Sequential([keras.Input((4,)), keras.layers.ReLU(), keras.layers.Dense(4)]),
                    keras.Sequential([keras.Input((4,)), keras.layers.Dense(4), keras.layers.ReLU(max_value=6.0)]),
                    keras.Sequential([keras.Input((4,)), keras.layers.Dense(4), keras.layers.ReLU(), keras.layers.ReLU()]),
                    unbuilt, []):
            raises(ValueError, lambda bad=bad: rtf.ResidentMLP(ctx, bad), f"tf ResidentMLP devia recusar {bad}")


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


def f32_to_bf16_bits(x):
    """Oráculo do teste: arredondamento a bfloat16 (ao mais próximo, empate no par) reimplementado em NumPy, sem NaN."""
    u = np.ascontiguousarray(x, dtype=np.float32).view(np.uint32).astype(np.uint64)
    return ((u + 0x7FFF + ((u >> 16) & 1)) >> 16).astype(np.uint16)


def bf16_bits_to_f32(bits):
    """Os bits de bfloat16 como float32 (exato)."""
    return (bits.astype(np.uint32) << 16).view(np.float32)


def exact_inputs(m, n, k):
    """Matrizes de múltiplos pequenos de potências de 2: exatas em float16 e bfloat16, e as somas também (D-026)."""
    i, j = np.arange(m * k), np.arange(k * n)
    a = ((((i * 7) % 23) - 11) * 0.25).reshape(m, k).astype(np.float32)
    b = ((((j * 5) % 19) - 9) * 0.125).reshape(k, n).astype(np.float32)
    return a, b


def case_half():
    """Meia precisão no Context (só NumPy): fp16 pelos arrays, bf16 pelos bits, formas, erros e filtro de capacidade."""
    with roda.Context(remotes=[]) as ctx:
        check(any(d.has_gemm_f16 and d.has_gemm_bf16 for d in ctx.devices), "nenhum dispositivo com meia precisão")
        cpu = ["cpu:0"]
        for m, n, k in ((37, 29, 41), (3, 3, 3), (1, 1, 1), (5, 7, 1), (64, 64, 64), (1, 1, 2049)):
            a32, b32 = exact_inputs(m, n, k)
            ref = a32.astype(np.float64) @ b32.astype(np.float64)  # exata
            a16, b16 = a32.astype(np.float16), b32.astype(np.float16)
            c = ctx.matmul(a16, b16, only=cpu)
            check(c.dtype == np.float16 and c.shape == (m, n), f"fp16 {m}x{n}x{k}: tipo/forma {c.dtype} {c.shape}")
            check(np.array_equal(c.view(np.uint16), ref.astype(np.float16).view(np.uint16)),
                  f"fp16 {m}x{n}x{k} na CPU: não bate bit a bit com o NumPy")
            # Todos os dispositivos: até 1 ulp (o packHalf2x16 de uma GPU pode arredondar para zero).
            call = ctx.matmul(a16, b16, parts=min(4, m))
            err = np.abs(call.astype(np.float64) - ref)
            check(bool(np.all(err <= np.abs(ref) * 2.0 ** -10 + 2.0 ** -24)), f"fp16 {m}x{n}x{k}: erro máx {err.max()}")
            # bf16 pelos bits: o arredondamento é do RODA em todo dispositivo, então tem de bater bit a bit.
            ab, bb = f32_to_bf16_bits(a32), f32_to_bf16_bits(b32)
            want = f32_to_bf16_bits(ref.astype(np.float32))
            for only, parts in ((cpu, 0), (None, min(3, m))):
                got = ctx.matmul_bits(ab, bb, "bfloat16", only=only, parts=parts)
                check(got.dtype == np.uint16 and np.array_equal(got, want), f"bf16 {m}x{n}x{k} only={only}: não bate bit a bit")
        # Formas: vetor, dimensões da frente, lote e camada densa com viés, em fp16.
        a32, b32 = exact_inputs(7, 6, 5)
        x16 = a32.astype(np.float16)
        w16 = b32.T.copy().astype(np.float16)  # (saídas=6, entradas=5)
        v = ctx.matmul(x16[0], b32.astype(np.float16), only=cpu)
        check(v.shape == (6,) and v.dtype == np.float16, f"vetor: {v.shape} {v.dtype}")
        lead = np.stack([x16, x16 + np.float16(1)])  # (2, 7, 5)
        check(ctx.matmul(lead, b32.astype(np.float16), only=cpu).shape == (2, 7, 6), "dimensões da frente")
        ba = np.stack([x16, x16 + np.float16(1), x16 - np.float16(1)])
        bb16 = np.stack([b32.astype(np.float16)] * 3)
        out = ctx.bmm(ba, bb16, only=cpu)
        refb = ba.astype(np.float64) @ bb16.astype(np.float64)
        check(out.dtype == np.float16 and out.shape == (3, 7, 6) and np.allclose(out.astype(np.float64), refb, rtol=2e-3, atol=2e-3), "bmm fp16")
        bias = np.arange(6, dtype=np.float16)
        lin = ctx.linear(x16, w16, bias, only=cpu)
        reflin = x16.astype(np.float64) @ w16.astype(np.float64).T + bias.astype(np.float64)
        check(lin.dtype == np.float16 and np.allclose(lin.astype(np.float64), reflin, rtol=3e-3, atol=3e-2), "linear fp16 com viés")
        bmb = ctx.bmm_bits(f32_to_bf16_bits(np.stack([a32, a32])), f32_to_bf16_bits(np.stack([b32, b32])), "bfloat16", only=cpu)
        check(bmb.dtype == np.uint16 and bmb.shape == (2, 7, 6), "bmm_bits bf16")
        # dtype= explícito converte os dois operandos.
        conv = ctx.matmul(a32, b32, dtype="float16", only=cpu)
        check(conv.dtype == np.float16 and np.array_equal(conv, ctx.matmul(x16, b32.astype(np.float16), only=cpu)), "dtype= explícito")
        check(ctx.matmul(a32, b32, dtype=np.float16, only=cpu).dtype == np.float16, "dtype=np.float16")
        check(ctx.matmul(a32, b32, dtype="fp16", only=cpu).dtype == np.float16, "alias fp16")
        # Erros que não podem passar calados.
        raises(ValueError, lambda: ctx.matmul(x16, b32), "float16 com float32 misturados")
        raises(ValueError, lambda: ctx.matmul(a32, b32, dtype="int8"), "dtype sem suporte")
        raises(ValueError, lambda: ctx.matmul(a32, b32, dtype="float64"), "float64 não é um dtype do RODA")
        raises(ValueError, lambda: ctx.matmul_bits(a32, b32, "bfloat16"), "bits que não são uint16")
        raises(ValueError, lambda: ctx.matmul_bits(f32_to_bf16_bits(a32), f32_to_bf16_bits(b32), "float32"), "matmul_bits em float32")
        raises(ValueError, lambda: ctx.bmm_bits(a32, b32, "float16"), "bmm_bits que não são uint16")
        raises(ValueError, lambda: ctx.matmul(x16, x16), "formas incompatíveis em meia precisão")
        # Sem o tipo nas GPUs: as capacidades chegam ao Python e um dispositivo sem o tipo é recusado com erro claro.
        os.environ["RODA_VULKAN_NO_GEMM_HALF"] = "1"
        try:
            with roda.Context(remotes=[]) as ctx2:
                vk = [d for d in ctx2.devices if d.backend == "vulkan"]
                check(all(not d.has_gemm_f16 and not d.has_gemm_bf16 for d in vk), "o env não chegou às capacidades")
                check(any(d.id == "cpu:0" and d.has_gemm_f16 for d in ctx2.devices), "cpu:0 perdeu o fp16")
                check(len(ctx2.matmul(x16, b32.astype(np.float16)).shape) == 2 and
                      [s.id for s in ctx2.last_shares] == ["cpu:0"], f"o bloco foi a um dispositivo sem o tipo: {ctx2.last_shares}")
                if vk:
                    try:
                        ctx2.matmul(x16, b32.astype(np.float16), only=[vk[0].id])
                        check(False, "dispositivo sem o tipo aceito")
                    except roda.RodaError as e:
                        check(e.status_name == "unavailable" and "float16" in str(e), f"erro errado: {e}")
        finally:
            os.environ.pop("RODA_VULKAN_NO_GEMM_HALF", None)


def case_half_remote():
    """Meia precisão num dispositivo remoto (um `roda serve` em loopback): o mesmo resultado, bit a bit, da CPU local."""
    with tempfile.TemporaryDirectory() as tmp:
        proc, port, key = start_server(tmp)
        try:
            with roda.Context(remotes=[f"127.0.0.1:{port}"], key_file=key) as ctx:
                remote = [d for d in ctx.devices if d.backend == "remote" and d.has_gemm_f16 and d.has_gemm_bf16]
                check(len(remote) >= 1, f"nenhum dispositivo remoto com meia precisão: {[d.id for d in ctx.devices]}")
                if remote:
                    rid = remote[0].id
                    a32, b32 = exact_inputs(33, 17, 20)
                    ref = a32.astype(np.float64) @ b32.astype(np.float64)
                    a16, b16 = a32.astype(np.float16), b32.astype(np.float16)
                    got = ctx.matmul(a16, b16, parts=4, only=[rid])
                    shares = ctx.last_shares  # lido antes da próxima chamada, que o troca
                    local = ctx.matmul(a16, b16, only=["cpu:0"])
                    check(got.dtype == np.float16 and np.array_equal(got, local), "fp16 remoto diferente do da CPU local")
                    check([sh.id for sh in shares] == [rid] and shares[0].rows == 33, f"o remoto não fez tudo: {shares}")
                    gb = ctx.matmul_bits(f32_to_bf16_bits(a32), f32_to_bf16_bits(b32), "bfloat16", parts=3, only=[rid])
                    check(np.array_equal(gb, f32_to_bf16_bits(ref.astype(np.float32))), "bf16 remoto não bate bit a bit")
        finally:
            proc.terminate()
            proc.wait(timeout=20)


def case_half_ml_dtypes():
    """bfloat16 em arrays do NumPy (pacote ``ml_dtypes``); sai com 77 (pulado) se o pacote não existe."""
    try:
        import ml_dtypes
    except ImportError:
        print("python_test half_ml_dtypes: ml_dtypes ausente; pulado")
        sys.exit(SKIP)
    bf = ml_dtypes.bfloat16
    with roda.Context(remotes=[]) as ctx:
        a32, b32 = exact_inputs(11, 9, 13)
        ref = a32.astype(np.float64) @ b32.astype(np.float64)
        c = ctx.matmul(a32.astype(bf), b32.astype(bf), only=["cpu:0"])
        check(c.dtype == bf and c.shape == (11, 9), f"bfloat16: {c.dtype} {c.shape}")
        check(np.array_equal(c.view(np.uint16), f32_to_bf16_bits(ref.astype(np.float32))), "bfloat16 pelo array: não bate bit a bit")
        check(ctx.matmul(a32, b32, dtype="bfloat16", only=["cpu:0"]).dtype == bf, "dtype='bfloat16' explícito")
        raises(ValueError, lambda: ctx.matmul(a32.astype(bf), b32.astype(np.float16)), "bfloat16 com float16")
        raises(ValueError, lambda: ctx.matmul(a32.astype(bf), b32), "bfloat16 com float32")
        out = ctx.bmm(np.stack([a32, a32]).astype(bf), np.stack([b32, b32]).astype(bf), only=["cpu:0"])
        check(out.dtype == bf and out.shape == (2, 11, 9), "bmm bfloat16")
        lin = ctx.linear(a32.astype(bf), b32.T.copy().astype(bf), np.ones(9, dtype=np.float32).astype(bf), only=["cpu:0"])
        check(lin.dtype == bf and np.allclose(lin.astype(np.float64), ref + 1.0, rtol=2e-2, atol=2e-2), "linear bfloat16")


cases = {"model": case_model, "layered": case_layered, "resident": case_resident, "half": case_half, "half_remote": case_half_remote, "half_ml_dtypes": case_half_ml_dtypes, "config": case_config, "checkpoint": case_checkpoint, "numpy": case_numpy, "remote": case_remote, "torch": case_torch, "tf": case_tf}
if case not in cases:
    print(f"python_test: caso desconhecido: {case}", file=sys.stderr)
    sys.exit(2)
cases[case]()
if failures:
    print(f"python_test {case}: {failures} falha(s)", file=sys.stderr)
    sys.exit(1)
print(f"python_test {case}: ok")

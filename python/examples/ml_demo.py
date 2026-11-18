#!/usr/bin/env python3
"""Experimento da ponte de ML (D-021): as GPUs dividem multiplicações do NumPy, do PyTorch e do Keras?

Abre um contexto com os dispositivos locais e os de cada --remote, confere os resultados contra o
framework e mostra quantas linhas cada dispositivo calculou e quanto tempo levou. A seção [4] compara a mesma
camada com os pesos enviados a cada chamada e com os pesos residentes nos dispositivos (D-033).

Uso: python/examples/ml_demo.py [--remote HOST:PORTA]... [--key-file ARQ] [--dim N] [--batch N]
                                [--repeat R] [--all-devices]
  --remote HOST:PORTA  servidor `roda serve` a usar também (repetível); sem ele, só esta máquina
  --key-file ARQ       chave da rede (padrão: roda.key)
  --dim N              lado das matrizes do teste de matmul, 64 a 8192 (padrão: 2048)
  --batch N            linhas do lote que passa pelo modelo, 1 a 65536 (padrão: 4096)
  --repeat R           repetições de cada medição, 1 a 50 (padrão: 3); sai a mediana
  --all-devices        usa também a CPU e os drivers por software (padrão: só GPUs de verdade)
Saída: 0 se todos os resultados conferem; 1 se algum difere ou um erro ocorreu; 2 uso errado.
Uma medição só não prova desempenho geral: registre ambiente, comando e variação (CLAUDE.md).
"""
import argparse
import copy
import os
import statistics
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

try:
    import numpy as np  # noqa: E402
except ImportError:
    # D-041: diz o passo anterior em vez do traceback cru (o `make ml-demo` já confere antes; isto cobre quem roda o script direto).
    sys.exit("ml_demo: numpy not found: before this, run 'python3 -m pip install numpy' (the demo multiplies NumPy arrays)")

import roda  # noqa: E402

p = argparse.ArgumentParser(description="RODA ML bridge demo: do the GPUs share framework matmuls?")
p.add_argument("--remote", action="append", default=[], metavar="HOST:PORT")
p.add_argument("--key-file", default="roda.key")
p.add_argument("--dim", type=int, default=2048)
p.add_argument("--batch", type=int, default=4096)
p.add_argument("--repeat", type=int, default=3)
p.add_argument("--all-devices", action="store_true")
args = p.parse_args()
if not (64 <= args.dim <= 8192 and 1 <= args.batch <= 65536 and 1 <= args.repeat <= 50):
    p.error("--dim 64-8192, --batch 1-65536, --repeat 1-50")

failed = False


def timed(fn):
    """Mediana e desvio, em ms, de --repeat execuções; devolve também o último resultado."""
    times, out = [], None
    for _ in range(args.repeat):
        t0 = time.perf_counter()
        out = fn()
        times.append((time.perf_counter() - t0) * 1e3)
    sd = statistics.stdev(times) if len(times) > 1 else 0.0
    return statistics.median(times), sd, out


def shares_text(ctx):
    return "  ".join(f"{s.id}={s.rows} rows/{s.tasks} blk ({s.busy_ms:.0f} ms)" for s in ctx.last_shares)


def verdict(ok, what):
    global failed
    failed = failed or not ok
    print(f"  {'PASS' if ok else 'FAIL'}  {what}")


gpu_only = not args.all_devices
with roda.Context(remotes=args.remote, key_file=args.key_file) as ctx:
    print(f"roda {ctx.version}; devices:")
    for d in ctx.devices:
        kind = "software" if d.is_software else "GPU"
        print(f"  {d.id:10s} {kind:8s} gemm={'yes' if d.has_gemm else 'no '} {d.name}")
    workers = [d for d in ctx.devices if d.has_gemm and not (gpu_only and d.is_software)]
    if not workers:
        print("no eligible device (try --all-devices)", file=sys.stderr)
        sys.exit(1)
    kw = {"gpu_only": gpu_only}

    # ---- 1. NumPy: uma multiplicação grande, em cada dispositivo sozinho e em todos juntos ----
    n = args.dim
    rng = np.random.default_rng(1)
    a = rng.standard_normal((n, n), dtype=np.float32)
    b = rng.standard_normal((n, n), dtype=np.float32)
    print(f"\n[1] matmul {n}x{n} @ {n}x{n} float32, {args.repeat} run(s), median +- sd")
    med, sd, want = timed(lambda: a @ b)
    print(f"  numpy (host CPU, BLAS)      {med:9.1f} +- {sd:6.1f} ms")
    best = None
    for d in workers:
        med, sd, got = timed(lambda d=d: ctx.matmul(a, b, only=[d.id], **kw))
        ok = np.allclose(got, want, rtol=1e-3, atol=1e-2)
        failed = failed or not ok
        best = med if best is None else min(best, med)
        print(f"  {d.id:10s} alone            {med:9.1f} +- {sd:6.1f} ms  {'ok' if ok else 'WRONG RESULT'}")
    if len(workers) > 1:
        med, sd, got = timed(lambda: ctx.matmul(a, b, **kw))
        ok = np.allclose(got, want, rtol=1e-3, atol=1e-2)
        failed = failed or not ok
        print(f"  all {len(workers)} together             {med:9.1f} +- {sd:6.1f} ms  {'ok' if ok else 'WRONG RESULT'}"
              f"   {best / med:.2f}x the best single")
        print(f"  split: {shares_text(ctx)}")

    # ---- 2. PyTorch: um modelo pronto com as nn.Linear trocadas ----
    try:
        import torch
        import roda.torch as rt
    except ImportError:
        print("\n[2] PyTorch: not installed; skipped (NOT tested)")
    else:
        torch.manual_seed(2)
        model = torch.nn.Sequential(
            torch.nn.Linear(1024, 2048), torch.nn.ReLU(),
            torch.nn.Linear(2048, 2048), torch.nn.ReLU(),
            torch.nn.Linear(2048, 512),
        )
        x = torch.randn(args.batch, 1024)
        print(f"\n[2] PyTorch {torch.__version__}: MLP 1024-2048-2048-512, batch {args.batch}")
        with torch.no_grad():
            med, sd, want_t = timed(lambda: model(x))
        print(f"  torch (host CPU)            {med:9.1f} +- {sd:6.1f} ms")
        resend = copy.deepcopy(model)
        rt.offload_linears(resend, ctx, resident=False, **kw)
        with torch.no_grad():
            med, sd, _ = timed(lambda: resend(x))
        print(f"  roda, weights sent each call {med:8.1f} +- {sd:6.1f} ms")
        swapped = rt.offload_linears(model, ctx, **kw)
        with torch.no_grad():
            model(x)  # a primeira chamada envia os pesos; fica fora da medida
            med, sd, got_t = timed(lambda: model(x))
        print(f"  roda, resident weights      {med:9.1f} +- {sd:6.1f} ms  ({swapped} Linear layers; first call not timed)")
        print(f"  split of the last layer: {shares_text(ctx)}")
        verdict(torch.allclose(got_t, want_t, rtol=1e-3, atol=1e-3),
                f"same output as PyTorch (max abs diff {float((got_t - want_t).abs().max()):.2e})")
        verdict(len(ctx.last_shares) == len(workers) or len(workers) == 1,
                f"every eligible device computed part of it ({len(ctx.last_shares)} of {len(workers)})")

    # ---- 3. TensorFlow/Keras: uma Dense pronta ----
    os.environ.setdefault("TF_CPP_MIN_LOG_LEVEL", "3")
    try:
        import tensorflow as tf
        import roda.tf as rtf
    except ImportError:
        print("\n[3] TensorFlow/Keras: not installed; skipped (NOT tested)")
    else:
        tf.random.set_seed(3)
        dense = tf.keras.layers.Dense(2048, activation="relu")
        xt = tf.random.normal((args.batch, 1024))
        print(f"\n[3] TensorFlow {tf.__version__}: Dense 1024->2048 + relu, batch {args.batch}")
        want_k = dense(xt)  # constrói a camada
        med, sd, want_k = timed(lambda: dense(xt))
        print(f"  keras (host)                {med:9.1f} +- {sd:6.1f} ms")
        layer = rtf.Dense(ctx, dense, **kw)
        med, sd, got_k = timed(lambda: layer(xt))
        print(f"  roda                        {med:9.1f} +- {sd:6.1f} ms")
        print(f"  split: {shares_text(ctx)}")
        verdict(np.allclose(got_k.numpy(), want_k.numpy(), rtol=1e-3, atol=1e-3),
                f"same output as Keras (max abs diff {float(np.max(np.abs(got_k.numpy() - want_k.numpy()))):.2e})")

    # ---- 4. Pesos residentes (D-033): a mesma camada com os pesos enviados a cada chamada e guardados no dispositivo ----
    k4 = args.dim
    a4 = rng.standard_normal((args.batch, k4), dtype=np.float32)
    w4 = rng.standard_normal((k4, k4), dtype=np.float32)
    print(f"\n[4] resident weights: activations {args.batch}x{k4} @ weights {k4}x{k4} float32 "
          f"({w4.nbytes / 2**20:.1f} MiB of weights), {args.repeat} run(s), median +- sd")
    print(f"  {'device':10s} {'weights sent each call':>26s} {'resident weights':>26s}   gain  uploads")
    cases = [([d.id], d.id) for d in workers] + ([(None, f"all {len(workers)}")] if len(workers) > 1 else [])
    for only, label in cases:
        med_send, sd_send, want4 = timed(lambda only=only: ctx.matmul(a4, w4, only=only, **kw))
        with ctx.tensor(w4) as t4:
            ctx.matmul(a4, t4, only=only, **kw)  # a primeira conta envia os pesos; fica fora da medida
            med_res, sd_res, got4 = timed(lambda only=only: ctx.matmul(a4, t4, only=only, **kw))
            uploads, used = t4.uploads, len(only) if only else len(workers)
        ok = np.allclose(got4, want4, rtol=1e-3, atol=1e-2) and 1 <= uploads <= used
        failed = failed or not ok
        print(f"  {label:10s} {med_send:14.1f} +- {sd_send:6.1f} ms {med_res:14.1f} +- {sd_res:6.1f} ms  {med_send / med_res:5.2f}x  {uploads}"
              f"{'' if ok else '  WRONG RESULT OR UPLOAD COUNT'}")
    print("  gain = time with weights sent each call / time with resident weights; uploads = devices that received the weights")

print("\nresult:", "FAILED" if failed else "all outputs match the frameworks")
sys.exit(1 if failed else 0)

/**
 * @file main.cpp
 * @brief Programa `roda`: lê a linha de comando e chama o comando (um `.cpp` por comando).
 * @details Códigos de saída: 0 sucesso; 1 algum dispositivo falhou (ou o pedido não existe);
 * 2 uso errado (opção desconhecida, opção de outro comando, valor fora da faixa). Toda opção
 * lida aqui tem de aparecer no ::kUsage (o teste `cli_cases` confere).
 */
#include "cli.hpp"

#include "roda/log.hpp"
#include "roda/remote.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

/** @brief Elementos do selftest sem `--elements` (1 Mi floats = 4 MiB por buffer). */
constexpr std::size_t kSelftestElements = 1u << 20;

/** @brief Elementos do bench sem `--elements` (4 Mi floats = 16 MiB por buffer: o barramento domina o custo fixo). */
constexpr std::size_t kBenchElements = 1u << 22;

/** @brief Maior `--elements` (256 Mi floats = 1 GiB por buffer; os comandos usam dois). */
constexpr std::size_t kMaxElements = 1u << 28;

/** @brief Rodadas medidas do bench sem `--repeat`. */
constexpr unsigned kBenchRepeat = 20;

/** @brief Maior `--repeat`. */
constexpr unsigned kMaxRepeat = 10000;

/** @brief Rodadas descartadas do bench sem `--warmup`. */
constexpr unsigned kBenchWarmup = 3;

/** @brief Maior `--warmup`. */
constexpr unsigned kMaxWarmup = 1000;

/** @brief Tarefas do spread sem `--tasks`. */
constexpr unsigned kSpreadTasks = 32;

/** @brief Maior `--tasks`. */
constexpr unsigned kMaxTasks = 100000;

/** @brief Rodadas de cada caso do spread sem `--repeat`. */
constexpr unsigned kSpreadRepeat = 3;

/** @brief Elementos por tarefa do spread sem `--elements` (1 Mi floats = 4 MiB por buffer). */
constexpr std::size_t kSpreadElements = 1u << 20;

/** @brief `--dim` do `bench --kernel gemm` sem a opção (matrizes de 256 x 256: 16 M multiplicações; 256 KiB por matriz, grande o bastante para o compute não sumir no custo fixo). */
constexpr std::size_t kBenchGemmDim = 256;

/** @brief `--dim` do `spread --kernel gemm` sem a opção (matrizes de 128 x 128: 2 M multiplicações por tarefa). */
constexpr std::size_t kSpreadGemmDim = 128;

/** @brief `--iters` do spread sem a opção (uma aplicação do saxpy por tarefa). */
constexpr unsigned kSpreadIters = 1;

/** @brief Menor `--remote-timeout-ms`, em ms (0,5 s): abaixo disso um quadro grande nunca cabe. */
constexpr std::size_t kMinRemoteTimeoutMs = 500;

/** @brief Maior `--remote-timeout-ms`, em ms (10 min). */
constexpr std::size_t kMaxRemoteTimeoutMs = 600000;

/** @brief Maior `--max-model-gib` do serve (1 TiB). */
constexpr std::size_t kMaxModelGib = 1024;

/** @brief Maior `--model-quota-gib` do serve (16 TiB; o mesmo teto de ::roda::kMaxModelTotalLimit). */
constexpr std::size_t kMaxModelQuotaGib = 16384;

/** @brief Maior `--reconnect-s`, em segundos (1 hora; o mesmo teto de ::roda::kMaxReconnectWindowMs). */
constexpr std::size_t kMaxReconnectS = 3600;

/** @brief Elementos do `split` sem `--elements` (4 Mi floats = 16 MiB por buffer: a cópia domina o custo fixo). */
constexpr std::size_t kSplitElements = 1u << 22;

/** @brief Rodadas de cada caso do `split` sem `--repeat`. */
constexpr unsigned kSplitRepeat = 5;

/** @brief Dimensão padrão do `roda matmul` (D x D x D; 1024: 2^30 multiplicações, acima do corte automático de ::roda::kMinSplitMacs). */
constexpr std::size_t kMatmulDim = 1024;
/** @brief Chamadas padrão do `roda matmul` no mesmo runtime (5: a primeira mede, as outras mostram o efeito de `--skip-slow`). */
constexpr unsigned kMatmulRepeat = 5;

/** @brief Maior `--parts` do `split`. */
constexpr std::size_t kMaxSplitParts = 64;

/** @brief Maior número de `--stage` do `plan` (o mesmo limite da biblioteca). */
constexpr std::size_t kMaxPlanStagesCli = roda::kMaxPlanStages;

/** @brief Elementos do `stability` sem `--elements` (1 Mi floats = 4 MiB por buffer). */
constexpr std::size_t kStabilityElements = 1u << 20;

/** @brief Duração do `stability` sem `--seconds`, em segundos. */
constexpr unsigned kStabilitySeconds = 60;

/** @brief Maior `--seconds` do `stability`, em segundos (24 h). */
constexpr std::size_t kMaxStabilitySeconds = 86400;

/** @brief Maior quantidade de `--remote` numa linha de comando. */
constexpr std::size_t kMaxRemotes = 8;

/** @brief Maior `--max-payload-mib` do serve (1 GiB). */
constexpr std::size_t kMaxPayloadMib = 1024;

/** @brief Maior `--idle-timeout-s` do serve, em segundos (um dia). */
constexpr std::size_t kMaxIdleTimeoutS = 86400;
/** @brief Maior `--max-connections` do serve. */
constexpr std::size_t kMaxConnections = 64;

/** @brief Texto do `--help`. */
constexpr const char *kUsage =
    "Usage: roda [--log LEVEL] [--remote HOST:PORT --key-file PATH] <command> [options]\n"
    "\n"
    "Commands:\n"
    "  info [--json]                  List backends and devices found on this machine.\n"
    "  selftest [--device ID] [--elements N]\n"
    "                                 Run saxpy (y = a*x + y) on each device (or only ID,\n"
    "                                 e.g. vulkan:0) and compare with the CPU reference.\n"
    "                                 N: 1 to 268435456 (default 1048576).\n"
    "  bench [--device ID] [--kernel K] [--elements N] [--dim D] [--repeat R] [--warmup W] [--json]\n"
    "                                 Time upload, compute and download separately, on the\n"
    "                                 host and (when available) on the device clock.\n"
    "                                 K: saxpy (default) or gemm (D x D x D matrix product;\n"
    "                                 D: 1 to 1024, default 256; --elements does not apply).\n"
    "                                 N: 1 to 268435456 (default 4194304); R: 1 to 10000\n"
    "                                 (default 20); W: 0 to 1000 (default 3).\n"
    "  spread [--tasks T] [--kernel K] [--elements N] [--iters I] [--dim D] [--policy P] [--repeat R]\n"
    "         [--gpu-only] [--json]\n"
    "                                 Run T independent saxpy tasks on each device alone, then\n"
    "                                 on all devices through the shared queue, and compare.\n"
    "                                 T: 1 to 100000 (default 32); N: as above (default\n"
    "                                 1048576); I: 1 to 64 saxpy passes per task (default 1;\n"
    "                                 more passes = more compute per byte moved); K: saxpy\n"
    "                                 (default) or gemm (D x D x D matrix product per task, D:\n"
    "                                 1 to 1024, default 128; --elements and --iters then do not\n"
    "                                 apply, and a device without gemm is reported as SKIPPED\n"
    "                                 and left out of 'all'); R: 1 to\n"
    "                                 10000 (default 3). P: pull (default; the free device takes\n"
    "                                 the next task) or cost (in the tail, a slow device leaves\n"
    "                                 the task to a faster one that would finish sooner; needs\n"
    "                                 tasks of similar size) or hedge (pull, and an idle device\n"
    "                                 runs a duplicate of the task another one is still running\n"
    "                                 when it expects to finish first; the first result wins).\n"
    "                                 T x N x 4 bytes must fit in 1 GiB (the\n"
    "                                 batch check keeps every result). --gpu-only skips cpu:0\n"
    "                                 and software drivers.\n"
    "  matmul [--dim D] [--repeat R] [--parts P] [--policy P] [--skip-slow] [--decreasing] [--gpu-only]\n"
    "         [--device ID] [--json]\n"
    "                                 C = A*B (D x D x D, float32) cut into row blocks across the\n"
    "                                 devices, R calls on ONE runtime: a tool to MEASURE the options.\n"
    "                                 D: 1 to 4096 (default 1024); R: 1 to 10000 (default 5); P (parts):\n"
    "                                 1 to 4096 (default automatic); policy: pull (default) or cost.\n"
    "                                 --skip-slow leaves out a device more than 8x slower than the\n"
    "                                 fastest by the speed measured in the PREVIOUS calls of this run\n"
    "                                 (so call 1 never excludes anything); --decreasing makes the\n"
    "                                 last blocks smaller. Shows each call's time, GFLOP/s and the\n"
    "                                 split per device, the speed the runtime learned, and the median\n"
    "                                 of calls 2..R. 8 rows of C are checked against the host outside\n"
    "                                 the timing. Exit 1 on an error or a wrong result.\n"
    "  split [--elements N] [--parts P] [--weights W] [--repeat R] [--gpu-only] [--json]\n"
    "                                 ONE saxpy cut into contiguous pieces, one per device (or P\n"
    "                                 pieces dealt round-robin), run in parallel and reassembled;\n"
    "                                 compared with the whole task on each device alone. W: equal\n"
    "                                 (default) or speed (proportional to each device alone).\n"
    "                                 N: as above (default 4194304); P: 1 to 64; R: 1 to 10000\n"
    "                                 (default 5).\n"
    "  plan --stage NAME:WEIGHTS_MIB:PEAK_MIB:once|loop[:OUT_MIB] [--stage ...] [--link-mib-s N] [--disk-path FILE] [--disk-mib-s N] [--local-mib N] [--remote-model NAME] [--measure] [--json]\n"
    "                                 Where each stage of a workload runs, by the memory of the\n"
    "                                 devices (local and --remote). once = runs once and unloads\n"
    "                                 (a text encoder); loop = weights stay resident (diffusion\n"
    "                                 steps). Says what does not fit and how many MiB are brought\n"
    "                                 in again on every run. 1 to 16 stages; sizes in whole MiB\n"
    "                                 (0 to 1048576); --link-mib-s (1 to 1000000) is the network\n"
    "                                 bandwidth to time the transfers. --measure times each\n"
    "                                 device (a 1024^3 GEMM and a 64 MiB write) and the link\n"
    "                                 through a --remote device, so the plan can prefer the\n"
    "                                 faster device and say how long moving the weights takes.\n"
    "                                 Memory and bytes moved only: it does not estimate compute\n"
    "                                 time. Weights larger than this machine's RAM come from the\n"
    "                                 disk: --disk-path FILE reads part of the model file to time\n"
    "                                 the disk (best effort: the system cache is dropped with\n"
    "                                 posix_fadvise, so it may be optimistic; on Windows it reads unbuffered), or\n"
    "                                 --disk-mib-s N (1 to 1000000) gives the speed by hand.\n"
    "                                 --remote-model NAME asks the --remote server to time ITS disk\n"
    "                                 on a file already in its model directory, and --measure then\n"
    "                                 also asks it for the bandwidth of ITS devices (not the network's).\n"
    "  apply --stage NAME:WEIGHTS_MIB:PEAK_MIB:once|loop[:OUT_MIB] [--stage ...] [--model STAGE=FILE ...]\n"
    "        [--link-mib-s N] [--disk-path FILE] [--disk-mib-s N] [--local-mib N] [--force] [--dry-run]\n"
    "                                 Run the whole plan: (1) measure the devices and plan, (2) bring\n"
    "                                 each --model to the machine its stage runs on (a stage placed on\n"
    "                                 a --remote server gets the file sent to its model directory: the\n"
    "                                 sha256 is checked there, a cut transfer resumes, and a file\n"
    "                                 already there with the same size is skipped: the content is NOT\n"
    "                                 compared, --force sends it again), (3) plan again with that\n"
    "                                 server's disk measured from there. The model keeps its file\n"
    "                                 name on the server. --dry-run says what it would send and sends\n"
    "                                 nothing. --local-mib N caps this machine's devices to N MiB\n"
    "                                 (1 to 1073741824) for the plan only (also in 'plan'), to show a\n"
    "                                 small machine. Other options as in 'plan'. Needs --remote and\n"
    "                                 --key-file to place anything remotely; the server needs\n"
    "                                 --model-dir. Exit 1 if a file or the transfer fails.\n"
    "  stability [--device ID] [--elements N] [--seconds S] [--json]\n"
    "                                 Run saxpy in a loop on each device (or only ID) for S seconds,\n"
    "                                 checking every result; report errors, throughput change from\n"
    "                                 the first to the last tenth of the run, and the temperatures\n"
    "                                 and GPU clock found in the sysfs. S: 1 to 86400 (default 60);\n"
    "                                 N: as above (default 1048576). Exit 1 if any device erred.\n"
    "  serve --key-file PATH [--listen ADDR:PORT] [--max-payload-mib M] [--max-connections C]\n"
    "        [--idle-timeout-s S] [--model-dir DIR] [--max-model-gib G] [--model-quota-gib Q]\n"
    "                                 Share this machine's devices over TCP (authenticated with\n"
    "                                 the key, not encrypted). ADDR:PORT default 127.0.0.1:7700\n"
    "                                 (port 0 = any free port); M: 1 to 1024 (default 64);\n"
    "                                 C: 1 to 64 (default 4). S: seconds a connection may stay\n"
    "                                 without a request, 1 to 86400 (default 600); 0 = never\n"
    "                                 close an idle connection (a dead peer is still dropped\n"
    "                                 by TCP keepalive in about 25 s). Stops on Ctrl+C.\n"
    "                                 --model-dir DIR lets an authenticated client write model\n"
    "                                 files into DIR (nowhere else; checked name, size limit\n"
    "                                 --max-model-gib G, 1 to 1024, default 64; the sha256 is\n"
    "                                 checked before the file appears; off unless given).\n"
    "                                 --model-quota-gib Q caps the whole directory (finished\n"
    "                                 files plus partial uploads, plus the incoming file; a file\n"
    "                                 being replaced does not count): 1 to 16384, default 0 = no\n"
    "                                 quota. A cut upload leaves a partial file that the next\n"
    "                                 'model-put' of the same name resumes.\n"
    "  layers --widths W0,W1,...,Wn [--rows R] [--micro-rows U] [--micro-batches B] [--device-mib N]\n"
    "         [--measure] [--gpu-only] [--json]\n"
    "                                 Cut a random MLP (layer i: Wi -> Wi+1, ReLU except the last)\n"
    "                                 by LAYERS across the devices (local and --remote): each holds\n"
    "                                 only its own run of layers, so what counts is the SUM of the\n"
    "                                 devices' memory; the batch flows through them in micro-batches.\n"
    "                                 Fills the fastest device first (--measure times them), then the\n"
    "                                 next; if it all fits on one, only that one is used. W: 1 to\n"
    "                                 1048576, 2 to 257 of them; R: 1 to 1000000 (default 256);\n"
    "                                 U: 1 to 16777216 (default 256), the rows of one micro-batch the\n"
    "                                 cut reserves memory for; B: 0 = automatic. --device-mib N caps\n"
    "                                 EACH device's memory (this run only) to show the cut on a\n"
    "                                 machine with memory to spare. Checks the result against a host\n"
    "                                 reference when affordable. Exit 1 if it does not fit, a device\n"
    "                                 fails or the result differs.\n"
    "  model-put --file PATH [--name NAME] [--no-resume]\n"
    "                                 Send a model file to the --remote server's model directory\n"
    "                                 (D-044). The server must run with --model-dir. NAME: 1 to 64\n"
    "                                 of A-Z a-z 0-9 . _ - (not starting with a dot; default: the\n"
    "                                 file's name). The size and the sha256 are checked on the\n"
    "                                 server before the file appears. A cut transfer leaves a\n"
    "                                 partial file there and the next run of the same name RESUMES\n"
    "                                 from it, after checking that the bytes already there are the\n"
    "                                 start of your file (otherwise it starts over); --no-resume\n"
    "                                 always starts over. Needs --remote and --key-file.\n"
    "  keygen --out PATH              Write a new random 256-bit key (mode 0600, never overwrites).\n"
    "\n"
    "Options:\n"
    "  --remote HOST:PORT             Also use the devices of a 'roda serve' (as remote:N,\n"
    "                                 remote1:N...). Repeat up to 8 times. Needs --key-file.\n"
    "  --key-file PATH                Shared key (from 'roda keygen') for --remote and serve.\n"
    "  --remote-timeout-ms MS         Deadline of each request to a --remote server (connect,\n"
    "                                 send and reply). MS: 500 to 600000 (default 30000).\n"
    "                                 Past it the device is lost (device_lost/timeout).\n"
    "  --reconnect-s S                After a drop, keep trying to reconnect to a --remote server\n"
    "                                 for up to S seconds (0 to 3600; 0 = never, the default: a\n"
    "                                 cable drop cuts, Wi-Fi may wait). The operation that saw the\n"
    "                                 drop fails and buffers made before it are lost (device_lost).\n"
    "                                 In the runtime the device is suspended meanwhile: queued\n"
    "                                 tasks wait for it instead of failing.\n"
    "  --log LEVEL                    error, warn (default), info or debug. Same as RODA_LOG.\n"
    "  --help                         Show this text.\n"
    "  --version                      Show the version, commit and compiler.\n"
    "\n"
    "Environment:\n"
    "  RODA_LOG                       Log level (see --log).\n"
    "  RODA_VULKAN_LIBRARY            Path of the Vulkan loader (default libvulkan.so.1; vulkan-1.dll in System32 on Windows).\n"
    "  RODA_VULKAN_FORCE_STAGING=1    Never map Vulkan buffers; always copy through staging.\n"
    "  RODA_VULKAN_WINDOW_BYTES=N     Smaller kernel window (tests the split of big buffers).\n"
    "  RODA_VULKAN_ASSUME_WRITE_COMBINED=1  Treat mapped Vulkan buffers as uncached (write-combined)\n"
    "                                 memory: reads go through a cached staging buffer, as on RADV\n"
    "                                 (tests that read path on any driver).\n"
    "  RODA_VULKAN_NO_GEMM=1          Vulkan devices refuse gemm and report gemm=no (tests the\n"
    "                                 'device without the operation' path; escape hatch for a\n"
    "                                 driver that miscomputes it).\n"
    "  RODA_VULKAN_NO_GEMM_HALF=1     Vulkan devices refuse the fp16 and bf16 gemm and report\n"
    "                                 gemm_f16=no gemm_bf16=no (same use as RODA_VULKAN_NO_GEMM).\n"
    "  RODA_VULKAN_NO_DENSE=1         Vulkan devices refuse the dense layer and report dense=no\n"
    "                                 (same use as RODA_VULKAN_NO_GEMM).\n"
    "  RODA_VULKAN_NO_DENSE_HALF=1    Vulkan devices refuse the fp16 and bf16 dense layer and report\n"
    "                                 dense_f16=no dense_bf16=no (same use as RODA_VULKAN_NO_GEMM).\n"
    "  RODA_MEASURE_GEMM_DIM=N        TESTS ONLY: the GEMM size of the device measurement, 16 to 1024\n"
    "                                 (default 1024). A small GEMM ends in milliseconds under a\n"
    "                                 sanitizer, but the GFLOP/s it gives mean nothing.\n"
    "  RODA_SYSFS_ROOT=PATH           Where 'stability' reads sensors (default /sys; tests point it\n"
    "                                 at a fake tree).\n"
    "  RODA_SPLIT_CORRUPT_PIECE=I     Test only: spoil piece I of 'split' (counted from 0, in the\n"
    "                                 whole-task case it is the single piece), so the check must fail.\n"
    "  RODA_STABILITY_CORRUPT_ITER=I  Test only: spoil iteration I of 'stability', so the check\n"
    "                                 must count an error.\n"
    "  RODA_LAYERS_CORRUPT_RESULT=1   Test only: spoil the first output of 'layers', so the check\n"
    "                                 against the host reference must fail (proves it still runs).\n"
    "  RODA_BENCH_CORRUPT_RESULT=1    Test only: spoil the first element of the result 'bench' reads\n"
    "                                 back, so its check must fail (proves the check still runs).\n"
    "  RODA_MATMUL_CORRUPT_RESULT=1   Test only: spoil C[0] of 'matmul', so its check against the host\n"
    "                                 must fail (proves the check still runs).\n"
    "  RODA_SPREAD_CORRUPT_TASK=I     Test only: spoil the result of spread task I, so the batch\n"
    "                                 check must fail (proves the check still runs).\n"
    "\n"
    "Exit codes: 0 ok, 1 a device failed or was not found, 2 bad usage.\n";

/**
 * @brief Mostra o erro de uso e a ajuda no stderr.
 * @param msg O que estava errado.
 * @return 2.
 */
int usage_error(const std::string &msg) {
    std::fprintf(stderr, "roda: %s\n\n%s", msg.c_str(), kUsage);
    return 2;
}

/**
 * @brief Lê um inteiro sem sinal em [lo, hi].
 * @param text O texto; NULL dá vazio. @param lo Mínimo. @param hi Máximo.
 * @return O valor, ou vazio se não é número decimal ou está fora da faixa.
 */
std::optional<std::size_t> parse_size(const char *text, std::size_t lo, std::size_t hi) {
    if (!text || !*text || *text == '-' || *text == '+')
        return std::nullopt;
    char *end = nullptr;
    errno = 0;
    unsigned long long v = std::strtoull(text, &end, 10);
    if (errno || *end || v < lo || v > hi)
        return std::nullopt;
    return static_cast<std::size_t>(v);
}

} // namespace

int main(int argc, char **argv) {
    std::string command;
    bool json = false;
    std::string device_id;
    std::optional<std::size_t> elements;
    std::optional<unsigned> repeat;
    unsigned warmup = kBenchWarmup;
    unsigned tasks = kSpreadTasks;
    unsigned iters = kSpreadIters;
    roda::SchedPolicy policy = roda::SchedPolicy::pull;
    bool hedge = false; // --policy hedge: fila pull com a duplicação da última tarefa (D-032)
    roda::cli::SpreadKernel kernel = roda::cli::SpreadKernel::saxpy;
    std::optional<std::size_t> dim;
    bool iters_given = false;
    unsigned seconds = kStabilitySeconds;
    std::size_t parts = 0;
    bool by_speed = false;
    std::size_t remote_timeout_ms = 0; // 0 = o padrão do RemoteConfig
    std::size_t reconnect_s = 0;       // 0 = nunca reconecta (o cabo)
    roda::cli::LayersOptions layers;   // layers
    std::string model_file;            // model-put --file
    std::string model_name;            // model-put --name
    bool model_resume = true;          // model-put sem --no-resume
    std::vector<roda::cli::ApplyModel> apply_models; // apply --model
    bool apply_force = false;          // apply --force
    bool apply_dry_run = false;        // apply --dry-run
    bool gpu_only = false;
    bool skip_slow = false;            // matmul --skip-slow
    bool decreasing = false;           // matmul --decreasing
    std::size_t matmul_parts = 0;      // matmul --parts (0 = automático)
    roda::cli::PlanOptions plan;
    std::vector<std::string> remotes;
    std::string key_file;
    std::string keygen_out;
    roda::cli::ServeOptions serve;
    serve.max_payload = roda::kDefaultMaxPayload;
    serve.max_connections = 4;

    for (int i = 1; i < argc; ++i) {
        const std::string_view a = argv[i];
        auto need_value = [&]() -> const char * { return i + 1 < argc ? argv[++i] : nullptr; };
        const bool takes_device = command == "selftest" || command == "bench" || command == "stability";
        const bool takes_elements = takes_device || command == "spread" || command == "split";
        if (a == "--help" || a == "-h") {
            std::fputs(kUsage, stdout);
            return 0;
        } else if (a == "--version") {
            std::printf("%s\n", roda::cli::version_line().c_str());
            return 0;
        } else if (a == "--log") {
            const char *v = need_value();
            roda::LogLevel level;
            if (!v || !roda::log_parse_level(v, level))
                return usage_error("--log needs error, warn, info or debug");
            roda::log_set_level(level);
        } else if (a == "--remote") {
            const char *v = need_value();
            std::string h;
            uint16_t p = 0;
            if (!v || !roda::cli::parse_host_port(v, h, p) || p == 0)
                return usage_error("--remote needs HOST:PORT (e.g. 192.168.0.10:7700)");
            if (remotes.size() >= kMaxRemotes)
                return usage_error(std::format("at most {} --remote", kMaxRemotes));
            remotes.emplace_back(v);
        } else if (a == "--key-file") {
            const char *v = need_value();
            if (!v || !*v)
                return usage_error("--key-file needs a path");
            key_file = v;
        } else if (a == "--out" && command == "keygen") {
            const char *v = need_value();
            if (!v || !*v)
                return usage_error("--out needs a path");
            keygen_out = v;
        } else if (a == "--listen" && command == "serve") {
            const char *v = need_value();
            if (!v || !roda::cli::parse_host_port(v, serve.host, serve.port))
                return usage_error("--listen needs ADDR:PORT (e.g. 127.0.0.1:7700 or 0.0.0.0:7700)");
        } else if (a == "--max-payload-mib" && command == "serve") {
            auto v = parse_size(need_value(), 1, kMaxPayloadMib);
            if (!v)
                return usage_error(std::format("--max-payload-mib needs a number from 1 to {}", kMaxPayloadMib));
            serve.max_payload = static_cast<uint32_t>(*v << 20);
        } else if (a == "--max-connections" && command == "serve") {
            auto v = parse_size(need_value(), 1, kMaxConnections);
            if (!v)
                return usage_error(std::format("--max-connections needs a number from 1 to {}", kMaxConnections));
            serve.max_connections = static_cast<unsigned>(*v);
        } else if (a == "--idle-timeout-s" && command == "serve") {
            auto v = parse_size(need_value(), 0, kMaxIdleTimeoutS);
            if (!v)
                return usage_error(std::format("--idle-timeout-s needs a number from 0 to {} (0 = never)", kMaxIdleTimeoutS));
            serve.idle_timeout_s = static_cast<unsigned>(*v);
        } else if (a == "--stage" && (command == "plan" || command == "apply")) {
            const char *v = need_value();
            if (!v)
                return usage_error("--stage wants NAME:WEIGHTS_MIB:PEAK_MIB:once|loop[:OUT_MIB]");
            auto st = roda::cli::parse_stage_spec(v);
            if (!st.is_ok())
                return usage_error(st.status().message());
            if (plan.stages.size() >= kMaxPlanStagesCli)
                return usage_error(std::format("plan takes at most {} --stage", kMaxPlanStagesCli));
            plan.stages.push_back(std::move(st.value()));
        } else if (a == "--disk-path" && (command == "plan" || command == "apply")) {
            const char *v = need_value();
            if (!v || !*v)
                return usage_error("--disk-path needs the path of an existing file (the model)");
            plan.disk_path = v;
        } else if (a == "--disk-mib-s" && (command == "plan" || command == "apply")) {
            auto v = parse_size(need_value(), 1, roda::cli::kMaxPlanLinkMiBs);
            if (!v)
                return usage_error(std::format("--disk-mib-s needs a number from 1 to {}", roda::cli::kMaxPlanLinkMiBs));
            plan.disk_mib_s = *v;
        } else if (a == "--local-mib" && (command == "plan" || command == "apply")) {
            auto v = parse_size(need_value(), 1, 1073741824);
            if (!v)
                return usage_error("--local-mib needs a number from 1 to 1073741824");
            plan.local_mib = *v;
        } else if (a == "--model" && command == "apply") {
            const char *v = need_value();
            const std::string_view spec = v ? v : "";
            const std::size_t eq = spec.find('=');
            if (eq == std::string_view::npos || eq == 0 || eq + 1 == spec.size())
                return usage_error("--model wants STAGE=FILE (the stage's name and the model file it needs)");
            apply_models.push_back(roda::cli::ApplyModel{std::string(spec.substr(0, eq)), std::string(spec.substr(eq + 1))});
        } else if (a == "--force" && command == "apply") {
            apply_force = true;
        } else if (a == "--dry-run" && command == "apply") {
            apply_dry_run = true;
        } else if (a == "--measure" && (command == "plan" || command == "layers")) {
            plan.measure = true;
            layers.measure = true;
        } else if (a == "--link-mib-s" && (command == "plan" || command == "apply")) {
            auto v = parse_size(need_value(), 1, roda::cli::kMaxPlanLinkMiBs);
            if (!v)
                return usage_error(std::format("--link-mib-s needs a number from 1 to {}", roda::cli::kMaxPlanLinkMiBs));
            plan.link_mib_s = *v;
        } else if (a == "--json" && (command == "info" || command == "bench" || command == "spread" || command == "stability" || command == "split" || command == "plan" || command == "layers" || command == "matmul")) {
            json = true;
        } else if (a == "--device" && (takes_device || command == "matmul")) {
            const char *v = need_value();
            if (!v || !*v)
                return usage_error("--device needs an id, e.g. vulkan:0");
            device_id = v;
        } else if (a == "--tasks" && command == "spread") {
            auto v = parse_size(need_value(), 1, kMaxTasks);
            if (!v)
                return usage_error(std::format("--tasks needs a number from 1 to {}", kMaxTasks));
            tasks = static_cast<unsigned>(*v);
        } else if (a == "--iters" && command == "spread") {
            auto v = parse_size(need_value(), 1, roda::cli::kMaxSaxpyIters);
            if (!v)
                return usage_error(std::format("--iters needs a number from 1 to {}", roda::cli::kMaxSaxpyIters));
            iters = static_cast<unsigned>(*v);
            iters_given = true;
        } else if (a == "--widths" && command == "layers") {
            const char *v = need_value();
            if (!v)
                return usage_error("--widths needs W0,W1,...,Wn (layer i takes Wi and gives Wi+1)");
            std::vector<std::size_t> ws;
            const std::string_view text = v;
            for (std::size_t pos = 0; pos <= text.size();) {
                const std::size_t c = text.find(',', pos);
                const std::string piece(text.substr(pos, c == std::string_view::npos ? c : c - pos));
                auto w = parse_size(piece.c_str(), 1, roda::cli::kMaxLayerWidth);
                if (!w)
                    return usage_error(std::format("--widths: each width is a number from 1 to {} (got '{}')", roda::cli::kMaxLayerWidth, piece));
                ws.push_back(*w);
                if (c == std::string_view::npos)
                    break;
                pos = c + 1;
            }
            if (ws.size() < 2 || ws.size() > roda::kMaxModelLayers + 1)
                return usage_error(std::format("--widths needs 2 to {} widths (a layer takes one and gives the next)", roda::kMaxModelLayers + 1));
            layers.widths = std::move(ws);
        } else if (a == "--rows" && command == "layers") {
            auto v = parse_size(need_value(), 1, 1000000);
            if (!v)
                return usage_error("--rows needs a number from 1 to 1000000");
            layers.rows = *v;
        } else if (a == "--micro-rows" && command == "layers") {
            auto v = parse_size(need_value(), 1, std::size_t{1} << 24);
            if (!v)
                return usage_error("--micro-rows needs a number from 1 to 16777216");
            layers.micro_rows = *v;
        } else if (a == "--micro-batches" && command == "layers") {
            auto v = parse_size(need_value(), 0, 1000000);
            if (!v)
                return usage_error("--micro-batches needs a number from 0 to 1000000 (0 = automatic)");
            layers.micro_batches = *v;
        } else if (a == "--device-mib" && command == "layers") {
            auto v = parse_size(need_value(), 1, std::size_t{1} << 30);
            if (!v)
                return usage_error("--device-mib needs a number from 1 to 1073741824");
            layers.device_mib = *v;
        } else if (a == "--file" && command == "model-put") {
            const char *v = need_value();
            if (!v || !*v)
                return usage_error("--file needs the path of the model file to send");
            model_file = v;
        } else if (a == "--name" && command == "model-put") {
            const char *v = need_value();
            if (!v || !*v)
                return usage_error("--name needs a model name (A-Z a-z 0-9 . _ -)");
            model_name = v;
        } else if (a == "--remote-model" && command == "plan") {
            const char *v = need_value();
            if (!v || !*v)
                return usage_error("--remote-model needs the name of a file in the server's model directory");
            plan.remote_model = v;
        } else if (a == "--model-dir" && command == "serve") {
            const char *v = need_value();
            if (!v || !*v)
                return usage_error("--model-dir needs an existing directory");
            serve.model_dir = v;
        } else if (a == "--model-quota-gib" && command == "serve") {
            auto v = parse_size(need_value(), 0, kMaxModelQuotaGib);
            if (!v)
                return usage_error(std::format("--model-quota-gib needs a number from 0 to {} (0 = no quota)", kMaxModelQuotaGib));
            serve.model_quota_gib = static_cast<unsigned>(*v);
        } else if (a == "--no-resume" && command == "model-put") {
            model_resume = false;
        } else if (a == "--max-model-gib" && command == "serve") {
            auto v = parse_size(need_value(), 1, kMaxModelGib);
            if (!v)
                return usage_error(std::format("--max-model-gib needs a number from 1 to {}", kMaxModelGib));
            serve.max_model_gib = static_cast<unsigned>(*v);
        } else if (a == "--reconnect-s" && command != "serve") {
            auto v = parse_size(need_value(), 0, kMaxReconnectS);
            if (!v)
                return usage_error(std::format("--reconnect-s needs a number from 0 to {} (0 = never)", kMaxReconnectS));
            reconnect_s = *v;
        } else if (a == "--remote-timeout-ms" && command != "serve") {
            auto v = parse_size(need_value(), kMinRemoteTimeoutMs, kMaxRemoteTimeoutMs);
            if (!v)
                return usage_error(std::format("--remote-timeout-ms needs a number from {} to {}", kMinRemoteTimeoutMs,
                                               kMaxRemoteTimeoutMs));
            remote_timeout_ms = *v;
        } else if (a == "--kernel" && (command == "spread" || command == "bench")) {
            const char *v = need_value();
            if (v && std::string_view(v) == "saxpy")
                kernel = roda::cli::SpreadKernel::saxpy;
            else if (v && std::string_view(v) == "gemm")
                kernel = roda::cli::SpreadKernel::gemm;
            else
                return usage_error("--kernel needs saxpy or gemm");
        } else if (a == "--dim" && command == "matmul") {
            auto v = parse_size(need_value(), 1, roda::cli::kMaxMatmulCmdDim);
            if (!v)
                return usage_error(std::format("--dim needs a number from 1 to {}", roda::cli::kMaxMatmulCmdDim));
            dim = *v;
        } else if (a == "--parts" && command == "matmul") {
            auto v = parse_size(need_value(), 1, roda::kMaxMatmulPieces);
            if (!v)
                return usage_error(std::format("--parts needs a number from 1 to {}", roda::kMaxMatmulPieces));
            matmul_parts = *v;
        } else if (a == "--policy" && command == "matmul") {
            const char *v = need_value();
            if (v && std::string_view(v) == "pull")
                policy = roda::SchedPolicy::pull;
            else if (v && std::string_view(v) == "cost")
                policy = roda::SchedPolicy::cost_aware;
            else
                return usage_error("--policy needs pull or cost (hedge is not available in matmul)");
        } else if (a == "--skip-slow" && command == "matmul") {
            skip_slow = true;
        } else if (a == "--decreasing" && command == "matmul") {
            decreasing = true;
        } else if (a == "--dim" && (command == "spread" || command == "bench")) {
            auto v = parse_size(need_value(), 1, roda::cli::kMaxSpreadGemmDim);
            if (!v)
                return usage_error(std::format("--dim needs a number from 1 to {}", roda::cli::kMaxSpreadGemmDim));
            dim = *v;
        } else if (a == "--policy" && command == "spread") {
            const char *v = need_value();
            hedge = false;
            if (v && std::string_view(v) == "pull") {
                policy = roda::SchedPolicy::pull;
            } else if (v && std::string_view(v) == "cost") {
                policy = roda::SchedPolicy::cost_aware;
            } else if (v && std::string_view(v) == "hedge") {
                policy = roda::SchedPolicy::pull;
                hedge = true;
            } else {
                return usage_error("--policy needs pull, cost or hedge");
            }
        } else if (a == "--gpu-only" && (command == "spread" || command == "split" || command == "layers" || command == "matmul")) {
            gpu_only = true;
        } else if (a == "--elements" && takes_elements) {
            auto v = parse_size(need_value(), 1, kMaxElements);
            if (!v)
                return usage_error(std::format("--elements needs a number from 1 to {}", kMaxElements));
            elements = *v;
        } else if (a == "--repeat" && (command == "bench" || command == "spread" || command == "split" || command == "matmul")) {
            auto v = parse_size(need_value(), 1, kMaxRepeat);
            if (!v)
                return usage_error(std::format("--repeat needs a number from 1 to {}", kMaxRepeat));
            repeat = static_cast<unsigned>(*v);
        } else if (a == "--parts" && command == "split") {
            auto v = parse_size(need_value(), 1, kMaxSplitParts);
            if (!v)
                return usage_error(std::format("--parts needs a number from 1 to {}", kMaxSplitParts));
            parts = *v;
        } else if (a == "--weights" && command == "split") {
            const char *v = need_value();
            if (v && std::string_view(v) == "equal")
                by_speed = false;
            else if (v && std::string_view(v) == "speed")
                by_speed = true;
            else
                return usage_error("--weights needs equal or speed");
        } else if (a == "--seconds" && command == "stability") {
            auto v = parse_size(need_value(), 1, kMaxStabilitySeconds);
            if (!v)
                return usage_error(std::format("--seconds needs a number from 1 to {}", kMaxStabilitySeconds));
            seconds = static_cast<unsigned>(*v);
        } else if (a == "--warmup" && command == "bench") {
            auto v = parse_size(need_value(), 0, kMaxWarmup);
            if (!v)
                return usage_error(std::format("--warmup needs a number from 0 to {}", kMaxWarmup));
            warmup = static_cast<unsigned>(*v);
        } else if (command.empty() && (a == "info" || a == "selftest" || a == "bench" || a == "spread" ||
                                       a == "serve" || a == "keygen" || a == "stability" || a == "split" || a == "plan" || a == "apply" || a == "model-put" || a == "layers" || a == "matmul")) {
            command = std::string(a);
        } else {
            return usage_error(std::format("unknown argument '{}'", a));
        }
    }
    if (command.empty())
        return usage_error("missing command");

    if (command == "keygen") {
        if (keygen_out.empty())
            return usage_error("keygen needs --out PATH");
        return roda::cli::cmd_keygen(keygen_out);
    }
    if (remote_timeout_ms != 0 && remotes.empty())
        return usage_error("--remote-timeout-ms needs --remote");
    if (reconnect_s != 0 && remotes.empty())
        return usage_error("--reconnect-s needs --remote");
    if (command == "spread") {
        if (kernel == roda::cli::SpreadKernel::gemm && (elements || iters_given))
            return usage_error("--elements and --iters are for the saxpy kernel; use --dim with --kernel gemm");
        if (kernel == roda::cli::SpreadKernel::saxpy && dim)
            return usage_error("--dim needs --kernel gemm");
        const std::size_t d = dim.value_or(kSpreadGemmDim);
        const std::size_t elems = kernel == roda::cli::SpreadKernel::gemm ? d * d : elements.value_or(kSpreadElements);
        if (static_cast<unsigned long long>(tasks) * elems * sizeof(float) > roda::cli::kSpreadVerifyBudgetBytes)
            return usage_error(std::format("spread keeps every result for the batch check: --tasks x --elements x 4 "
                                           "bytes must be at most {} bytes (lower one of them)",
                                           roda::cli::kSpreadVerifyBudgetBytes));
    }
    if (command == "serve" && key_file.empty())
        return usage_error("serve needs --key-file PATH (create one with 'roda keygen --out PATH')");
    if (command == "serve" && !remotes.empty())
        return usage_error("serve shares local devices only; --remote is not allowed");
    if (!remotes.empty() && key_file.empty())
        return usage_error("--remote needs --key-file PATH");

    roda::Registry reg = roda::Registry::with_default_backends();
    if (!remotes.empty()) {
        auto key = roda::load_key(key_file);
        if (!key.is_ok()) {
            // Regra de precedência (D-041): o erro diz o que rodar antes e por quê.
            std::fprintf(stderr, "roda: %s\n", key.status().to_string().c_str());
            std::fprintf(stderr, "roda: before this, put the SAME key file the server uses at that path (copy it from the other machine), "
                                 "or create a new one with 'roda keygen --out PATH' (make keygen) and copy it to the server too: "
                                 "the server only accepts clients that prove they have its key\n");
            return 1;
        }
        for (std::size_t i = 0; i < remotes.size(); ++i) {
            roda::RemoteConfig rc;
            rc.name = i == 0 ? "remote" : std::format("remote{}", i);
            roda::cli::parse_host_port(remotes[i], rc.host, rc.port);
            rc.key = key.value();
            if (remote_timeout_ms != 0)
                rc.timeout_ms = static_cast<int>(remote_timeout_ms);
            rc.reconnect_window_ms = static_cast<int>(reconnect_s * 1000);
            reg.add(roda::make_remote_backend(std::move(rc)));
        }
    }
    reg.probe();
    // Regra de precedência (D-041): um servidor que não respondeu vira uma dica do passo anterior, não só o motivo técnico.
    for (const auto &r : reg.reports())
        if (r.name.starts_with("remote") && r.state == roda::BackendState::unavailable)
            std::fprintf(stderr, "roda: hint: %s is not serving: start the server on the other machine first "
                                 "('roda serve --listen IP:PORT --key-file KEY' there; from this repository: make link-remote), "
                                 "and check the cable and the address (make link)\n", r.name.c_str());
    if (command == "serve") {
        serve.key_file = key_file;
        return roda::cli::cmd_serve(reg, serve);
    }
    if (command == "info")
        return roda::cli::cmd_info(reg, json);
    if (command == "selftest")
        return roda::cli::cmd_selftest(reg, device_id, elements.value_or(kSelftestElements));
    if (command == "split") {
        roda::cli::SplitOptions sp;
        sp.elements = elements.value_or(kSplitElements);
        sp.repeat = repeat.value_or(kSplitRepeat);
        sp.parts = parts;
        sp.by_speed = by_speed;
        sp.gpu_only = gpu_only;
        sp.json = json;
        return roda::cli::cmd_split(reg, sp);
    }
    if (command == "layers") {
        if (layers.widths.empty())
            return usage_error("layers needs --widths W0,W1,...,Wn");
        layers.json = json;
        layers.gpu_only = gpu_only;
        return roda::cli::cmd_layers(reg, layers);
    }
    if (command == "matmul") {
        roda::cli::MatmulCmdOptions mm;
        mm.dim = dim.value_or(kMatmulDim);
        mm.repeat = repeat.value_or(kMatmulRepeat);
        mm.parts = matmul_parts;
        mm.policy = policy;
        mm.skip_slow = skip_slow;
        mm.decreasing = decreasing;
        mm.gpu_only = gpu_only;
        mm.device = device_id;
        mm.json = json;
        return roda::cli::cmd_matmul(reg, mm);
    }
    if (command == "model-put") {
        if (model_file.empty())
            return usage_error("model-put needs --file PATH");
        if (remotes.empty())
            return usage_error("model-put needs --remote (and --key-file)");
        return roda::cli::cmd_model_put(reg, model_file, model_name, model_resume);
    }
    if (command == "apply") {
        if (plan.stages.empty())
            return usage_error("apply needs at least one --stage NAME:WEIGHTS_MIB:PEAK_MIB:once|loop[:OUT_MIB]");
        for (const roda::cli::ApplyModel &am : apply_models)
            if (std::none_of(plan.stages.begin(), plan.stages.end(), [&](const roda::PlanStage &s) { return s.name == am.stage; }))
                return usage_error(std::format("--model names stage '{}', which is not among the --stage", am.stage));
        roda::cli::ApplyOptions ao;
        ao.plan = plan;
        ao.models = apply_models;
        ao.force = apply_force;
        ao.dry_run = apply_dry_run;
        return roda::cli::cmd_apply(reg, ao);
    }
    if (command == "plan") {
        if (plan.stages.empty())
            return usage_error("plan needs at least one --stage NAME:WEIGHTS_MIB:PEAK_MIB:once|loop[:OUT_MIB]");
        plan.json = json;
        return roda::cli::cmd_plan(reg, plan);
    }
    if (command == "stability") {
        roda::cli::StabilityOptions st;
        st.device = device_id;
        st.elements = elements.value_or(kStabilityElements);
        st.seconds = seconds;
        st.json = json;
        return roda::cli::cmd_stability(reg, st);
    }
    if (command == "spread") {
        roda::cli::SpreadOptions so;
        so.tasks = tasks;
        so.elements = elements.value_or(kSpreadElements);
        so.iters = iters;
        so.kernel = kernel;
        so.dim = dim.value_or(kSpreadGemmDim);
        so.policy = policy;
        so.hedge = hedge;
        so.gpu_only = gpu_only;
        so.repeat = repeat.value_or(kSpreadRepeat);
        so.json = json;
        return roda::cli::cmd_spread(reg, so);
    }
    if (kernel == roda::cli::SpreadKernel::gemm && elements)
        return usage_error("--elements is for the saxpy kernel; use --dim with --kernel gemm");
    if (kernel == roda::cli::SpreadKernel::saxpy && dim)
        return usage_error("--dim needs --kernel gemm");
    roda::cli::BenchOptions opt;
    opt.device = device_id;
    opt.elements = elements.value_or(kBenchElements);
    opt.kernel = kernel;
    opt.dim = dim.value_or(kBenchGemmDim);
    opt.repeat = repeat.value_or(kBenchRepeat);
    opt.warmup = warmup;
    opt.json = json;
    return roda::cli::cmd_bench(reg, opt);
}

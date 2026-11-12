# Experimento RODA — notebook-rtx4050

Data (UTC): 20261112T173912Z
Gerado por: tools/experiment.sh (higienizado). Plano: D-011 (docs/DECISOES.md). Limiares de decisão de D-011 são palpite.

Versão: roda 0.1.0-dev (commit 2bb042d-dirty, Clang 21.1.8, Release)
Sistema: Linux 7.0.0-43-generic

## Teto de sobreposição (etapa 0.3, `bench.json`)

Limite superior do que sobrepor cópia e computação economizaria; **não é medição**. Abaixo de 10% (D-011), B1 a B3 não entram.

- cpu:0: 34.2%
- vulkan:0: 11.1%
- vulkan:1: 0.7%
- vulkan:2: 32.5%
- remote:0: 0.5%
- remote:1: 0.1%
- remote:2: 1.4%

## Ruído (etapa 0.2, `noise_L2_local.json`)

Maior coeficiente de variação entre os casos (fração; 0,05 = 5%). Diferenças menores que isso não contam como ganho.

- maior cv: 0.0436

## Cargas (`spread`: melhor dispositivo sozinho e ganho do conjunto sobre ele)

| arquivo | melhor sozinho | ganho (x) |
|---|---|---|
| L1_local.json | vulkan:0 | 1.38 |
| L1_remote.json | vulkan:0 | 0.44 |
| L2_local.json | vulkan:1 | 1.61 |
| L2_remote.json | vulkan:0 | 1.33 |
| L3_local.json | vulkan:1 | 1.47 |
| L3_remote.json | vulkan:1 | 0.25 |
| L4_local.json | vulkan:1 | 1.29 |
| L4_remote.json | vulkan:1 | 1.71 |

"ganho" abaixo de 1 = o conjunto foi mais lento que o melhor sozinho; 0 ou "-" = sem medida (falha ou sem dispositivo).

## Falhas

Nenhuma.

## Como ler

- Fato: o que está nos `.json` e no `commands.log`. Inferência: qualquer conclusão sobre CPU, rede ou driver.
- Cada arquivo vale só para esta máquina, este driver e esta carga; lavapipe ≠ RADV ≠ NVIDIA.
- Registre o resultado em docs/HISTORICO.md só depois de repetir; um benchmark só não prova desempenho geral.

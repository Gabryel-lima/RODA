#!/bin/sh
# vk-validate.sh — roda a conformidade Vulkan sob as validation layers da Khronos
# (com validação de sincronização), uma vez com buffers mapeados e outra com staging.
#
# Falha se a camada acusar qualquer erro (VUID, "Validation Error", SYNC-HAZARD), se
# ela não estiver instalada (pacote vulkan-validationlayers) ou se o teste falhar.
# Sem dispositivo Vulkan (ou com a build configurada sem o backend), o teste sai com 77 e este script
# também: "pulado" nunca sai com 0. Saída: 0 validado; 1 erro da camada ou camada ausente; 2 uso errado;
# 77 pulado; outro = o código do teste que falhou.
# Ferramentas: sh, grep; o executável tests/test_conformance da build.
#
# Camadas fora do sistema: RODA_VK_LAYER_ROOT = pasta onde o pacote vulkan-validationlayers foi extraído, sem instalar
# (`apt download vulkan-validationlayers` e `dpkg -x` nela; o `tools/llm.sh setup` já faz isso para o glslc em .tools/root).
# Com ela, este script usa <pasta>/usr/share/vulkan/explicit_layer.d e <pasta>/usr/lib/x86_64-linux-gnu. Nada é instalado.
#
# Ambiente (só para os testes; vazio = o real): RODA_VK_SYSTEM_LAYER_DIRS = lista, separada por espaço, de pastas no lugar das três
#   pastas de camadas do sistema (/usr/share/vulkan/explicit_layer.d, /etc/vulkan/explicit_layer.d, /usr/local/share/vulkan/explicit_layer.d).
#   Serve para o teste não depender de a máquina ter as camadas instaladas (D-041).
#
# Uso: tools/vk-validate.sh <caminho do test_conformance>
#      tools/vk-validate.sh --help
case ${1:-} in
    -h|--help) awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; exit 0 ;;
    '') echo "vk-validate.sh: falta o caminho do test_conformance (veja --help)" >&2; exit 2 ;;
esac
bin=$1
[ -x "$bin" ] || { echo "FALTA  $bin: antes, make (a validação roda o binário compilado)" >&2; exit 2; }

found=0
for d in ${RODA_VK_SYSTEM_LAYER_DIRS:-/usr/share/vulkan/explicit_layer.d /etc/vulkan/explicit_layer.d /usr/local/share/vulkan/explicit_layer.d}; do
    [ -f "$d/VkLayer_khronos_validation.json" ] && found=1
done
extra_path=
if [ $found -eq 0 ] && [ -n "${RODA_VK_LAYER_ROOT:-}" ]; then
    d=$RODA_VK_LAYER_ROOT/usr/share/vulkan/explicit_layer.d
    if [ -f "$d/VkLayer_khronos_validation.json" ] && [ -f "$RODA_VK_LAYER_ROOT/usr/lib/x86_64-linux-gnu/libVkLayer_khronos_validation.so" ]; then
        found=1
        extra_path=$d
        export LD_LIBRARY_PATH="$RODA_VK_LAYER_ROOT/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
        echo "vk-validate.sh: usando as camadas extraídas em $RODA_VK_LAYER_ROOT (nada instalado)"
    fi
fi
[ $found -eq 1 ] || { echo "FALTA  validation layers do Vulkan: antes, sudo apt install vulkan-validationlayers (sem elas não há validação; o teste nunca sai 'ok' sem rodar)" >&2; exit 1; }

skipped=0
for st in 0 1; do
    echo "== RODA_VULKAN_FORCE_STAGING=$st"
    # A validação de sincronização liga por VK_LAYER_ENABLES nas camadas antigas. As novas (SDK 1.4.3xx) acusam o ajuste como
    # obsoleto: nelas, repete com VK_LAYER_VALIDATE_SYNC=1. Camada antiga não conhece o nome novo, por isso não se usa só ele.
    out=$(VK_LAYER_PATH="${extra_path:-${VK_LAYER_PATH:-}}" VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation \
          VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT \
          RODA_VULKAN_FORCE_STAGING=$st "$bin" vulkan 2>&1)
    rc=$?
    if printf '%s\n' "$out" | grep -q 'deprecated "enables" (VK_LAYER_ENABLES)'; then
        out=$(VK_LAYER_PATH="${extra_path:-${VK_LAYER_PATH:-}}" VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation \
              VK_LAYER_VALIDATE_SYNC=1 RODA_VULKAN_FORCE_STAGING=$st "$bin" vulkan 2>&1)
        rc=$?
        echo "(camada nova: validação de sincronização ligada por VK_LAYER_VALIDATE_SYNC=1)"
    fi
    printf '%s\n' "$out"
    if printf '%s\n' "$out" | grep -q 'VUID\|Validation Error\|SYNC-HAZARD'; then
        echo "vk-validate.sh: a camada de validação acusou erro" >&2; exit 1
    fi
    [ $rc -eq 77 ] && skipped=1 && continue
    [ $rc -eq 0 ] || exit $rc
done
if [ $skipped -eq 1 ]; then
    # Pulado NÃO é "passou": sai com 77 (como os testes sem hardware), para ninguém ler isto como validado.
    echo "vk-validate: pulado (nenhum dispositivo Vulkan nesta build: nada foi validado)"
    echo "  Se a máquina tem Vulkan, a pasta de build pode ter sido configurada sem ele: apague-a e rode de novo." >&2
    exit 77
fi
echo "vk-validate: ok"

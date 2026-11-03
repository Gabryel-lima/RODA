#!/bin/sh
# vk-validate.sh — roda a conformidade Vulkan sob as validation layers da Khronos
# (com validação de sincronização), uma vez com buffers mapeados e outra com staging.
#
# Falha se a camada acusar qualquer erro (VUID, "Validation Error", SYNC-HAZARD), se
# ela não estiver instalada (pacote vulkan-validationlayers) ou se o teste falhar.
# Sem dispositivo Vulkan, o teste sai com 77 (pulado) e isto também diz "pulado".
# Ferramentas: sh, grep; o executável tests/test_conformance da build.
#
# Uso: tools/vk-validate.sh <caminho do test_conformance>
#      tools/vk-validate.sh --help
case ${1:-} in
    -h|--help) awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; exit 0 ;;
    '') echo "vk-validate.sh: falta o caminho do test_conformance (veja --help)" >&2; exit 2 ;;
esac
bin=$1
[ -x "$bin" ] || { echo "vk-validate.sh: $bin não existe (rode make)" >&2; exit 2; }

found=0
for d in /usr/share/vulkan/explicit_layer.d /etc/vulkan/explicit_layer.d /usr/local/share/vulkan/explicit_layer.d; do
    [ -f "$d/VkLayer_khronos_validation.json" ] && found=1
done
[ $found -eq 1 ] || { echo "vk-validate.sh: validation layers não instaladas (pacote vulkan-validationlayers)" >&2; exit 1; }

skipped=0
for st in 0 1; do
    echo "== RODA_VULKAN_FORCE_STAGING=$st"
    out=$(VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation \
          VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT \
          RODA_VULKAN_FORCE_STAGING=$st "$bin" vulkan 2>&1)
    rc=$?
    printf '%s\n' "$out"
    if printf '%s\n' "$out" | grep -q 'VUID\|Validation Error\|SYNC-HAZARD'; then
        echo "vk-validate.sh: a camada de validação acusou erro" >&2; exit 1
    fi
    [ $rc -eq 77 ] && skipped=1 && continue
    [ $rc -eq 0 ] || exit $rc
done
if [ $skipped -eq 1 ]; then echo "vk-validate: pulado (nenhum dispositivo Vulkan)"; else echo "vk-validate: ok"; fi

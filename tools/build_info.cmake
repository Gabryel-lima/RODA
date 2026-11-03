# build_info.cmake — gera build_info.hpp com o commit do git, a cada build.
# Só reescreve o arquivo se o conteúdo mudou (não força recompilar à toa).
# Entrada: SRC (raiz do projeto), OUT (arquivo gerado), COMPILER, BUILD_TYPE.
# Ferramentas: cmake; git é opcional (sem git ou fora de um clone: "unknown").
set(commit "unknown")
set(dirty "false")
find_program(GIT git)
if(GIT)
  execute_process(COMMAND ${GIT} -C ${SRC} rev-parse --short HEAD
                  OUTPUT_VARIABLE c RESULT_VARIABLE rc OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  if(rc EQUAL 0)
    set(commit "${c}")
    execute_process(COMMAND ${GIT} -C ${SRC} status --porcelain --untracked-files=no
                    OUTPUT_VARIABLE st ERROR_QUIET)
    if(NOT st STREQUAL "")
      set(dirty "true")
    endif()
  endif()
endif()
set(text "/**
 * @file build_info.hpp
 * @brief Gerado por tools/build_info.cmake a cada build; não edite.
 */
#pragma once

namespace roda {

/** @brief Commit do git da build (curto), ou \"unknown\" fora de um clone. */
inline constexpr const char *kGitCommit = \"${commit}\";
/** @brief true se havia mudança não commitada em arquivo rastreado na hora da build. */
inline constexpr bool kGitDirty = ${dirty};
/** @brief Compilador e versão. */
inline constexpr const char *kCompiler = \"${COMPILER}\";
/** @brief Tipo da build do CMake (Release, Debug...). */
inline constexpr const char *kBuildType = \"${BUILD_TYPE}\";

} // namespace roda
")
if(EXISTS ${OUT})
  file(READ ${OUT} old)
  if(old STREQUAL text)
    return()
  endif()
endif()
file(WRITE ${OUT} "${text}")

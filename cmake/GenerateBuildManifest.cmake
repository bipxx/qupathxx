# Generates generated/build_manifest.hpp and generated/reader-plugin-host-source.json.
#
# Two entry points share this file:
#   * include(GenerateBuildManifest) at configure time (variables come from the
#     project scope; QPX_SOURCE_DIR / QPX_GENERATED_DIR are set by the caller).
#   * cmake -DQPX_SOURCE_DIR=... -DQPX_GENERATED_DIR=... -DQPX_PARAMS_FILE=...
#     -P GenerateBuildManifest.cmake at build time (target qupathxx_build_manifest).
# Outputs are only rewritten when their content changes, so up-to-date builds
# do not recompile cpp/provenance.cpp. The source digest algorithm is unchanged:
# sha256 over sorted "relative=filesha256\n" lines.

if(NOT DEFINED QPX_SOURCE_DIR OR NOT DEFINED QPX_GENERATED_DIR)
  message(FATAL_ERROR "GenerateBuildManifest requires QPX_SOURCE_DIR and QPX_GENERATED_DIR")
endif()
if(CMAKE_SCRIPT_MODE_FILE AND NOT DEFINED QPX_PARAMS_FILE)
  message(FATAL_ERROR "Direct cmake -P invocation of GenerateBuildManifest.cmake requires -DQPX_PARAMS_FILE=...")
endif()
if(DEFINED QPX_PARAMS_FILE)
  include("${QPX_PARAMS_FILE}")
endif()
if(NOT DEFINED QPX_MANIFEST_TEMPLATE)
  set(QPX_MANIFEST_TEMPLATE "${QPX_SOURCE_DIR}/cmake/build_manifest.hpp.in")
endif()

# Record the actual checked-out source bytes, independently of Git cleanliness.
file(GLOB_RECURSE QPX_BUILD_INPUTS
  "${QPX_SOURCE_DIR}/cpp/*.c"
  "${QPX_SOURCE_DIR}/cpp/*.cpp" "${QPX_SOURCE_DIR}/cpp/*.hpp" "${QPX_SOURCE_DIR}/cpp/*.h"
  "${QPX_SOURCE_DIR}/cpp/*.inc"
  "${QPX_SOURCE_DIR}/assets/fonts/*.ttf"
  "${QPX_SOURCE_DIR}/assets/ui/*.rml" "${QPX_SOURCE_DIR}/assets/ui/*.rcss"
  "${QPX_SOURCE_DIR}/cmake/*.cmake" "${QPX_SOURCE_DIR}/cmake/*.in"
  "${QPX_SOURCE_DIR}/src/*.py" "${QPX_SOURCE_DIR}/examples/*.cpp")
list(APPEND QPX_BUILD_INPUTS "${QPX_SOURCE_DIR}/CMakeLists.txt" "${QPX_SOURCE_DIR}/pyproject.toml")
file(GLOB_RECURSE QPX_PLUGIN_BUILD_RECIPES
  "${QPX_SOURCE_DIR}/examples/reader_plugin/*.cmake"
  "${QPX_SOURCE_DIR}/examples/reader_plugin/*.in")
list(APPEND QPX_BUILD_INPUTS ${QPX_PLUGIN_BUILD_RECIPES}
  "${QPX_SOURCE_DIR}/examples/reader_plugin/CMakeLists.txt"
  "${QPX_SOURCE_DIR}/examples/reader_plugin_project/CMakeLists.txt")
list(SORT QPX_BUILD_INPUTS)
set(QPX_SOURCE_MANIFEST "")
foreach(input IN LISTS QPX_BUILD_INPUTS)
  file(RELATIVE_PATH relative "${QPX_SOURCE_DIR}" "${input}")
  file(SHA256 "${input}" digest)
  string(APPEND QPX_SOURCE_MANIFEST "${relative}=${digest}\n")
endforeach()
string(SHA256 QPX_SOURCE_SHA256 "${QPX_SOURCE_MANIFEST}")

set(QPX_HOST_SOURCE_JSON
  "{\"schema\":\"qpx.reader-plugin-host-source/1\",\"source_sha256\":\"${QPX_SOURCE_SHA256}\",\"profile\":\"windows-x64-msvc${MSVC_VERSION}-release-md\"}\n")
set(QPX_HOST_SOURCE_PATH "${QPX_GENERATED_DIR}/reader-plugin-host-source.json")
set(QPX_HOST_SOURCE_OLD "")
if(EXISTS "${QPX_HOST_SOURCE_PATH}")
  file(READ "${QPX_HOST_SOURCE_PATH}" QPX_HOST_SOURCE_OLD)
endif()
if(NOT QPX_HOST_SOURCE_OLD STREQUAL QPX_HOST_SOURCE_JSON)
  file(WRITE "${QPX_HOST_SOURCE_PATH}" "${QPX_HOST_SOURCE_JSON}")
endif()

find_program(QPX_GIT_EXECUTABLE git)
set(QPX_GIT_REVISION "")
if(QPX_GIT_EXECUTABLE)
  execute_process(COMMAND "${QPX_GIT_EXECUTABLE}" rev-parse HEAD WORKING_DIRECTORY "${QPX_SOURCE_DIR}"
    OUTPUT_VARIABLE QPX_GIT_REVISION OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
endif()
if(NOT QPX_GIT_REVISION)
  set(QPX_GIT_REVISION "unknown")
endif()
set(QPX_GIT_STATUS "")
if(QPX_GIT_EXECUTABLE)
  execute_process(COMMAND "${QPX_GIT_EXECUTABLE}" status --porcelain WORKING_DIRECTORY "${QPX_SOURCE_DIR}"
    OUTPUT_VARIABLE QPX_GIT_STATUS ERROR_QUIET)
endif()
if(QPX_GIT_STATUS AND NOT QPX_GIT_REVISION STREQUAL "unknown")
  string(APPEND QPX_GIT_REVISION "+dirty")
endif()

# configure_file only rewrites the output when the content differs.
configure_file("${QPX_MANIFEST_TEMPLATE}" "${QPX_GENERATED_DIR}/build_manifest.hpp" @ONLY)

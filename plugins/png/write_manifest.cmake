foreach(required MODULE_FILE PROFILE OUTPUT PROVIDER NAME CONTRACT VERSION ICC)
  if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
    message(FATAL_ERROR "Missing PNG plugin manifest input: ${required}")
  endif()
endforeach()
if(NOT PROFILE MATCHES "^windows-x64-msvc[0-9]+-release-md$")
  message(FATAL_ERROR "Unexpected PNG plugin profile")
endif()
get_filename_component(module_name "${MODULE_FILE}" NAME)
if(NOT module_name MATCHES "^qpx_png(_icc)?_plugin[.]dll$")
  message(FATAL_ERROR "Unexpected PNG module name")
endif()
file(SHA256 "${MODULE_FILE}" digest)
if(ICC)
  set(icc_capability ", \"icc_profile\": true")
endif()
file(WRITE "${OUTPUT}" "{\n"
  "  \"schema\": \"qpx.reader-plugins/1\",\n"
  "  \"plugins\": [{\n"
  "    \"provider_id\": \"${PROVIDER}\",\n"
  "    \"display_name\": \"${NAME}\",\n"
  "    \"version\": \"${VERSION}\",\n"
  "    \"contract\": \"${CONTRACT}\",\n"
  "    \"abi\": 1,\n"
  "    \"profile\": \"${PROFILE}\",\n"
  "    \"capabilities\": {\"display_rgba\": true, \"raw_samples\": true${icc_capability}},\n"
  "    \"module\": {\"path\": \"${module_name}\", \"sha256\": \"${digest}\"},\n"
  "    \"dependencies\": []\n"
  "  }]\n}\n")

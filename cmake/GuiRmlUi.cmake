set(QUPATHXX_RMLUI_VISUAL_SOURCE_DIR "" CACHE PATH
  "Optional rmlui_visual developer checkout. An empty path uses the pinned source archive.")
set(workbench_source "${QUPATHXX_RMLUI_VISUAL_SOURCE_DIR}")
if(NOT workbench_source)
  set(workbench_archive "${CMAKE_CURRENT_SOURCE_DIR}/third_party/rmlui_visual-source.zip")
  set(workbench_lock "${CMAKE_CURRENT_SOURCE_DIR}/third_party/rmlui_visual-source.sha256")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${workbench_archive}" "${workbench_lock}")
  file(STRINGS "${workbench_lock}" workbench_pin LIMIT_COUNT 1)
  file(SHA256 "${workbench_archive}" workbench_sha)
  if(NOT workbench_sha STREQUAL workbench_pin)
    message(FATAL_ERROR "rmlui_visual source archive SHA-256 does not match ${workbench_lock}")
  endif()
  string(SUBSTRING "${workbench_sha}" 0 16 workbench_revision)
  set(workbench_source "${CMAKE_CURRENT_BINARY_DIR}/_deps/rvis-${workbench_revision}")
  set(workbench_stamp "${workbench_source}/.source-sha256")
  set(workbench_unpacked "")
  if(EXISTS "${workbench_stamp}")
    file(STRINGS "${workbench_stamp}" workbench_unpacked LIMIT_COUNT 1)
  endif()
  if(NOT workbench_unpacked STREQUAL workbench_sha OR NOT EXISTS "${workbench_source}/CMakeLists.txt")
    file(MAKE_DIRECTORY "${workbench_source}")
    file(ARCHIVE_EXTRACT INPUT "${workbench_archive}" DESTINATION "${workbench_source}")
    file(WRITE "${workbench_stamp}" "${workbench_sha}\n")
  endif()
  message(STATUS "Using pinned rmlui_visual source ${workbench_sha}")
endif()
if(NOT EXISTS "${workbench_source}/include/rmlui_visual/workbench.hpp")
  message(FATAL_ERROR "Expected rmlui_visual sources at ${workbench_source}. Check QUPATHXX_RMLUI_VISUAL_SOURCE_DIR.")
endif()

# Preserve pinned source overrides in existing Windows and offline GUI caches.
foreach(dependency RMLUI FREETYPE)
  if(FETCHCONTENT_SOURCE_DIR_QPX_${dependency} AND NOT FETCHCONTENT_SOURCE_DIR_${dependency})
    set(FETCHCONTENT_SOURCE_DIR_${dependency} "${FETCHCONTENT_SOURCE_DIR_QPX_${dependency}}")
  endif()
endforeach()

set(RMLUI_VISUAL_NOTICE_DIRECTORY qupathxx/licenses)
add_subdirectory("${workbench_source}" "${CMAKE_CURRENT_BINARY_DIR}/rmlui_visual")

set(QPX_GUI_RESOURCE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/assets/ui")
set(QPX_GUI_ARCHIVE_EXTENSION_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/assets/ui-extensions/org.qupathxx.archived-results.rvis.json")
set(QPX_GUI_DOCUMENT_EXTENSION_SOURCE "${workbench_source}/examples/notes/extensions/org.rmlui-visual.document-tools.rvis.json")
install(DIRECTORY "${QPX_GUI_RESOURCE_DIRECTORY}/" DESTINATION qupathxx/ui)
install(FILES "${workbench_source}/examples/notes/extensions/org.rmlui-visual.session-checklist.rvis.json"
  "${QPX_GUI_ARCHIVE_EXTENSION_SOURCE}" "${QPX_GUI_DOCUMENT_EXTENSION_SOURCE}"
  DESTINATION qupathxx/examples/ui-extensions)

function(qupathxx_copy_gui_resources target)
  add_custom_target(${target}_ui_resources
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
      "${QPX_GUI_RESOURCE_DIRECTORY}" "$<TARGET_FILE_DIR:${target}>/ui"
    COMMENT "Copying reloadable RmlUi resources")
  add_dependencies(${target} ${target}_ui_resources)
endfunction()

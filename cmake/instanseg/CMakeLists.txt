# LibTorch's ZLIB and protobuf targets belong to this directory. The core
# readers resolve their pinned libraries in the parent directory.
if(IS_DIRECTORY "${Torch_DIR}")
  get_filename_component(torch_prefix "${Torch_DIR}/../../.." ABSOLUTE)
  list(PREPEND CMAKE_PREFIX_PATH "${torch_prefix}")
endif()
find_package(Torch 2.14.1 EXACT CONFIG REQUIRED)
add_library(qupathxx_instanseg_runtime OBJECT ../../cpp/instanseg_torch.cpp)
target_compile_features(qupathxx_instanseg_runtime PRIVATE cxx_std_20)
target_link_libraries(qupathxx_instanseg_runtime PRIVATE ${TORCH_LIBRARIES})
target_sources(qupathxx_core PRIVATE $<TARGET_OBJECTS:qupathxx_instanseg_runtime>)
foreach(torch_library IN LISTS TORCH_LIBRARIES)
  target_link_libraries(qupathxx_core PRIVATE "$<LINK_ONLY:${torch_library}>")
endforeach()

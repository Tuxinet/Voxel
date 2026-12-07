include(./.env.cmake OPTIONAL RESULT_VARIABLE LOCAL_ENV)
message(STATUS "Local .env.cmake: ${LOCAL_ENV}")
 
cmake_minimum_required(VERSION 3.11.0)
 
set(NAME LveEngine)
 
message(STATUS "using ${CMAKE_GENERATOR}")
if (CMAKE_GENERATOR STREQUAL "MinGW Makefiles")
    if (NOT MINGW_PATH) 
      message(FATAL_ERROR "MINGW_PATH not set in .env.cmake")
    endif()
    set(USE_MINGW "True")
    set(CMAKE_C_COMPILER ${MINGW_PATH}/bin/gcc.exe)
    set(CMAKE_CXX_COMPILER  ${MINGW_PATH}/bin/g++.exe)
endif()
 
project(${NAME} VERSION 0.23.0)

# Default to an optimized build with debug info. An unoptimized build makes chunk
# meshing ~25x slower, which makes the world effectively unusable.
if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()
message(STATUS "Build type: ${CMAKE_BUILD_TYPE}")

# RelWithDebInfo is our day-to-day dev build: keep asserts and Vulkan validation
# layers (both keyed off NDEBUG) enabled. Use Release to turn them off.
string(REPLACE "-DNDEBUG" "" CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO}")

# 1. Set VULKAN_SDK_PATH in .env.cmake to target specific vulkan version
if (DEFINED VULKAN_SDK_PATH)
  set(Vulkan_INCLUDE_DIRS "${VULKAN_SDK_PATH}/Include") # 1.1 Make sure this include path is correct
  set(Vulkan_LIBRARIES "${VULKAN_SDK_PATH}/Lib") # 1.2 Make sure lib path is correct
  set(Vulkan_FOUND "True")
else()
  find_package(Vulkan REQUIRED) # throws error if could not find Vulkan
  message(STATUS "Found Vulkan: $ENV{VULKAN_SDK}")
endif()
if (NOT Vulkan_FOUND)
    message(FATAL_ERROR "Could not find Vulkan library!")
else()
    message(STATUS "Using vulkan lib at: ${Vulkan_LIBRARIES}")
endif()
 
 
# 2. Set GLFW_PATH in .env.cmake to target specific glfw
if (DEFINED GLFW_PATH)
  message(STATUS "Using GLFW path specified in .env")
  set(GLFW_INCLUDE_DIRS "${GLFW_PATH}/include")
  if (MSVC)
    set(GLFW_LIB "${GLFW_PATH}/lib-vc2019") # 2.1 Update lib-vc2019 to use same version as your visual studio
  elseif (CMAKE_GENERATOR STREQUAL "MinGW Makefiles")
    message(STATUS "USING MINGW")
    set(GLFW_LIB "${GLFW_PATH}/lib-mingw-w64") # 2.1 make sure matches glfw mingw subdirectory
  endif()
else()
  find_package(glfw3 3.3 REQUIRED)
  set(GLFW_LIB glfw)
  message(STATUS "Found GLFW")
endif()
if (NOT GLFW_LIB)
    message(FATAL_ERROR "Could not find glfw library!")
else()
    message(STATUS "Using glfw lib at: ${GLFW_LIB}")
endif()
 
include_directories(external)
 
# If TINYOBJ_PATH not specified in .env.cmake, try fetching from git repo
if (NOT TINYOBJ_PATH)
  message(STATUS "TINYOBJ_PATH not specified in .env.cmake, using external/tinyobjloader")
  set(TINYOBJ_PATH external/tinyobjloader)
endif()

# If FASTNOISE_PATH not specified in .env.cmake, try fetching from git repo
if (NOT FASTNOISELITE_PATH)
  message(STATUS "FASTNOISELITE_PATH not specified in .env.cmake, using external/FastNoiseLite")
  set(FASTNOISELITE_PATH external/FastNoiseLite)
endif()
 
find_package(Threads REQUIRED)
find_package(PkgConfig QUIET)

# Optional miniupnpc for automatic UPnP IGD port mapping (zero manual port forwarding).
set(MINIUPNPC_FOUND_LIB "")
if (PkgConfig_FOUND)
  pkg_check_modules(MINIUPNPC QUIET miniupnpc)
  if (MINIUPNPC_FOUND)
    set(MINIUPNPC_FOUND_LIB ${MINIUPNPC_LIBRARIES})
  endif()
endif()
if (NOT MINIUPNPC_FOUND_LIB)
  find_library(MINIUPNPC_LIB NAMES miniupnpc)
  if (MINIUPNPC_LIB)
    set(MINIUPNPC_FOUND_LIB ${MINIUPNPC_LIB})
  endif()
endif()

# Headless Vulkan-free simulation/gameplay/networking library shared by LveEngine, VoxelServer, and tests.
file(GLOB_RECURSE VOXEL_GAME_SOURCES "${PROJECT_SOURCE_DIR}/src/game/*.cpp")
file(GLOB_RECURSE VOXEL_NET_SOURCES "${PROJECT_SOURCE_DIR}/src/net/*.cpp")
set(VOXEL_CORE_SOURCES
  ${PROJECT_SOURCE_DIR}/src/world/world_generator.cpp
  ${PROJECT_SOURCE_DIR}/src/world/server_world.cpp
  ${PROJECT_SOURCE_DIR}/src/world/block_types.cpp
  ${PROJECT_SOURCE_DIR}/src/world/furniture_defs.cpp
  ${PROJECT_SOURCE_DIR}/src/world/settlement.cpp
  ${PROJECT_SOURCE_DIR}/src/world/settlement_stamp.cpp
  ${PROJECT_SOURCE_DIR}/src/world/settlement_city.cpp
  ${PROJECT_SOURCE_DIR}/src/world/settlement_city_stamp.cpp
  ${VOXEL_GAME_SOURCES}
  ${VOXEL_NET_SOURCES}
)
add_library(voxel_core STATIC ${VOXEL_CORE_SOURCES})
target_compile_features(voxel_core PUBLIC cxx_std_17)
target_include_directories(voxel_core PUBLIC
  ${PROJECT_SOURCE_DIR}/src
  ${PROJECT_SOURCE_DIR}/external
  ${FASTNOISELITE_PATH}
)
target_link_libraries(voxel_core PUBLIC Threads::Threads)
if (WIN32)
  # glm comes from GLM_PATH (.env.cmake) on Windows; Winsock + IP Helper for src/net.
  if (GLM_PATH)
    target_include_directories(voxel_core PUBLIC ${GLM_PATH})
  endif()
  target_link_libraries(voxel_core PUBLIC ws2_32 iphlpapi)
endif()
if (MINIUPNPC_FOUND_LIB)
  message(STATUS "Found miniupnpc: ${MINIUPNPC_FOUND_LIB}")
  target_compile_definitions(voxel_core PUBLIC LVE_HAS_MINIUPNPC=1)
  if (MINIUPNPC_INCLUDE_DIRS)
    target_include_directories(voxel_core PUBLIC ${MINIUPNPC_INCLUDE_DIRS})
  endif()
  if (MINIUPNPC_LIBRARY_DIRS)
    target_link_directories(voxel_core PUBLIC ${MINIUPNPC_LIBRARY_DIRS})
  endif()
  target_link_libraries(voxel_core PUBLIC ${MINIUPNPC_FOUND_LIB})
else()
  message(STATUS "miniupnpc not found; building with NAT-PMP fallback only")
  target_compile_definitions(voxel_core PUBLIC LVE_HAS_MINIUPNPC=0)
endif()

file(GLOB_RECURSE ALL_SRC_SOURCES "${PROJECT_SOURCE_DIR}/src/*.cpp")
set(SOURCES ${ALL_SRC_SOURCES})
list(REMOVE_ITEM SOURCES ${VOXEL_CORE_SOURCES})
list(REMOVE_ITEM SOURCES "${PROJECT_SOURCE_DIR}/src/server_main.cpp")

# Dear ImGui (vendored v1.92.9b, MIT): core + GLFW/Vulkan backends, for the debug UI.
set(IMGUI_DIR ${PROJECT_SOURCE_DIR}/external/imgui)
set(IMGUI_SOURCES
  ${IMGUI_DIR}/imgui.cpp
  ${IMGUI_DIR}/imgui_draw.cpp
  ${IMGUI_DIR}/imgui_tables.cpp
  ${IMGUI_DIR}/imgui_widgets.cpp
  ${IMGUI_DIR}/imgui_demo.cpp
  ${IMGUI_DIR}/backends/imgui_impl_glfw.cpp
  ${IMGUI_DIR}/backends/imgui_impl_vulkan.cpp
)

add_executable(${PROJECT_NAME} ${SOURCES} ${IMGUI_SOURCES})
target_include_directories(${PROJECT_NAME} PUBLIC ${IMGUI_DIR} ${IMGUI_DIR}/backends)
target_link_libraries(${PROJECT_NAME} voxel_core)
if(UNIX)
  # miniaudio (src/audio) loads the platform audio backends at runtime.
  target_link_libraries(${PROJECT_NAME} ${CMAKE_DL_LIBS} m)
endif()
 
target_compile_features(${PROJECT_NAME} PUBLIC cxx_std_17)
 
set_property(TARGET ${PROJECT_NAME} PROPERTY VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/build")
 
if (WIN32)
  message(STATUS "CREATING BUILD FOR WINDOWS")
 
  if (USE_MINGW)
    target_include_directories(${PROJECT_NAME} PUBLIC
      ${MINGW_PATH}/include
    )
    target_link_directories(${PROJECT_NAME} PUBLIC
      ${MINGW_PATH}/lib
    )
  endif()
 
  target_include_directories(${PROJECT_NAME} PUBLIC
    ${PROJECT_SOURCE_DIR}/src
    ${Vulkan_INCLUDE_DIRS}
    ${TINYOBJ_PATH}
    ${FASTNOISELITE_PATH}
    ${GLFW_INCLUDE_DIRS}
    ${GLM_PATH}
    )
 
  target_link_directories(${PROJECT_NAME} PUBLIC
    ${Vulkan_LIBRARIES}
    ${GLFW_LIB}
  )
 
  target_link_libraries(${PROJECT_NAME} glfw3 vulkan-1)
elseif (UNIX)
    message(STATUS "CREATING BUILD FOR UNIX")
    target_include_directories(${PROJECT_NAME} PUBLIC
      ${PROJECT_SOURCE_DIR}/src
      ${TINYOBJ_PATH}
      ${FASTNOISELITE_PATH}
    )
    target_link_libraries(${PROJECT_NAME} glfw ${Vulkan_LIBRARIES})
endif()

# Optional NVIDIA DLSS SDK (gitignored in external/dlss). When present, enable DLSS Ray Reconstruction.
# The NGX feature DLLs/SOs (nvngx_dlss*, lib/<platform>/rel|dev) are found at runtime by LveDevice.
set(DLSS_SDK_DIR "${PROJECT_SOURCE_DIR}/external/dlss")
if (WIN32)
  # nvsdk_ngx_d = dynamic CRT (/MD), matching CMake's default MSVC runtime; _dbg for Debug builds.
  set(DLSS_NGX_LIB "${DLSS_SDK_DIR}/lib/Windows_x86_64/x64/nvsdk_ngx_d.lib")
  set(DLSS_NGX_LIB_DEBUG "${DLSS_SDK_DIR}/lib/Windows_x86_64/x64/nvsdk_ngx_d_dbg.lib")
  if (NOT EXISTS "${DLSS_NGX_LIB_DEBUG}")
    set(DLSS_NGX_LIB_DEBUG "${DLSS_NGX_LIB}")
  endif()
  set(DLSS_NGX_LINK "$<IF:$<CONFIG:Debug>,${DLSS_NGX_LIB_DEBUG},${DLSS_NGX_LIB}>")
elseif (UNIX)
  set(DLSS_NGX_LIB "${DLSS_SDK_DIR}/lib/Linux_x86_64/libnvsdk_ngx.a")
  set(DLSS_NGX_LINK "${DLSS_NGX_LIB}" ${CMAKE_DL_LIBS})
endif()
if (DLSS_NGX_LIB AND EXISTS "${DLSS_SDK_DIR}/include/nvsdk_ngx_vk.h" AND EXISTS "${DLSS_NGX_LIB}")
  message(STATUS "Found NVIDIA DLSS SDK: ${DLSS_SDK_DIR}")
  target_compile_definitions(${PROJECT_NAME} PRIVATE LVE_HAS_DLSS_RR=1)
  target_include_directories(${PROJECT_NAME} PRIVATE "${DLSS_SDK_DIR}/include")
  target_link_libraries(${PROJECT_NAME} ${DLSS_NGX_LINK})
else()
  message(STATUS "NVIDIA DLSS SDK not found in ${DLSS_SDK_DIR}; building without DLSS Ray Reconstruction")
  target_compile_definitions(${PROJECT_NAME} PRIVATE LVE_HAS_DLSS_RR=0)
endif()
 
 
# WorldPreview: renders world generator biome maps for a seed (no Vulkan). See tools/world_preview.cpp.
add_executable(WorldPreview ${PROJECT_SOURCE_DIR}/tools/world_preview.cpp)
target_link_libraries(WorldPreview PRIVATE voxel_core)

# WorldGenTest: determinism + chunk-border consistency check for the world generator.
add_executable(WorldGenTest ${PROJECT_SOURCE_DIR}/tools/worldgen_test.cpp)
target_link_libraries(WorldGenTest PRIVATE voxel_core)

# TrollTest: headless run of Trollgeir's day (leave the cave, hunt, drag prey home, grill, bed).
add_executable(TrollTest ${PROJECT_SOURCE_DIR}/tools/troll_test.cpp)
target_link_libraries(TrollTest PRIVATE voxel_core)

# Standalone headless dedicated server (zero Vulkan/GLFW/ImGui dependencies).
if (EXISTS "${PROJECT_SOURCE_DIR}/src/server_main.cpp")
  add_executable(VoxelServer ${PROJECT_SOURCE_DIR}/src/server_main.cpp)
  target_link_libraries(VoxelServer PRIVATE voxel_core)
endif()

# Headless unit & integration tests (Catch2).
file(GLOB_RECURSE VOXEL_TEST_SOURCES "${PROJECT_SOURCE_DIR}/tests/*.cpp")
if (VOXEL_TEST_SOURCES)
  find_package(Catch2 3 QUIET)
  if (Catch2_FOUND)
    add_executable(VoxelTests ${VOXEL_TEST_SOURCES})
    target_link_libraries(VoxelTests PRIVATE voxel_core Catch2::Catch2WithMain)
  elseif (PkgConfig_FOUND)
    pkg_check_modules(CATCH2 QUIET catch2-with-main)
    if (CATCH2_FOUND)
      add_executable(VoxelTests ${VOXEL_TEST_SOURCES})
      target_include_directories(VoxelTests PRIVATE ${CATCH2_INCLUDE_DIRS})
      target_link_directories(VoxelTests PRIVATE ${CATCH2_LIBRARY_DIRS})
      target_link_libraries(VoxelTests PRIVATE voxel_core ${CATCH2_LIBRARIES})
    endif()
  endif()
endif()

############## Build SHADERS #######################
 
# Find all vertex and fragment sources within shaders directory
# taken from VBlancos vulkan tutorial
# https://github.com/vblanco20-1/vulkan-guide/blob/all-chapters/CMakeLists.txt
find_program(GLSL_VALIDATOR glslangValidator HINTS 
  ${Vulkan_GLSLANG_VALIDATOR_EXECUTABLE} 
  /usr/bin 
  /usr/local/bin 
  ${VULKAN_SDK_PATH}/Bin
  ${VULKAN_SDK_PATH}/Bin32
  $ENV{VULKAN_SDK}/Bin/ 
  $ENV{VULKAN_SDK}/Bin32/
)
 
# get all shader stages in the shaders directory; *.glsl files are shared #includes
file(GLOB_RECURSE GLSL_SOURCE_FILES
  "${PROJECT_SOURCE_DIR}/shaders/*.frag"
  "${PROJECT_SOURCE_DIR}/shaders/*.vert"
  "${PROJECT_SOURCE_DIR}/shaders/*.comp"
)
file(GLOB_RECURSE GLSL_INCLUDE_FILES "${PROJECT_SOURCE_DIR}/shaders/*.glsl")
 
foreach(GLSL ${GLSL_SOURCE_FILES})
  get_filename_component(FILE_NAME ${GLSL} NAME)
  set(SPIRV "${PROJECT_SOURCE_DIR}/shaders/${FILE_NAME}.spv")
  add_custom_command(
    OUTPUT ${SPIRV}
    COMMAND ${GLSL_VALIDATOR} -V --target-env vulkan1.3 -I${PROJECT_SOURCE_DIR}/shaders ${GLSL} -o ${SPIRV}
    DEPENDS ${GLSL} ${GLSL_INCLUDE_FILES})
  list(APPEND SPIRV_BINARY_FILES ${SPIRV})
endforeach(GLSL)
 
add_custom_target(
    Shaders
    DEPENDS ${SPIRV_BINARY_FILES}
)
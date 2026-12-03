cmake_minimum_required(VERSION 3.19)
project("my_llama_plugin" LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_compile_options(
    "$<$<COMPILE_LANGUAGE:C>:-O3>"
    "$<$<COMPILE_LANGUAGE:CXX>:-O3>"
    "$<$<COMPILE_LANGUAGE:C>:-DNDEBUG>"
    "$<$<COMPILE_LANGUAGE:CXX>:-DNDEBUG>"
)

# 16 KB page size（Android 15+ 要求），套用到所有 .so，包含 llama.cpp 的各個後端
add_link_options(
    "-Wl,-z,max-page-size=16384"
    "-Wl,-z,common-page-size=16384"
)

# 1. 指向我們放在 iOS 資料夾的 llama.cpp 源碼
set(LLAMA_SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../../../ios/Classes/core)

# GPU 後端開關（由 android/build.gradle.kts 傳入，可用 gradle.properties 覆寫）
option(MY_LLAMA_OPENCL "Build the OpenCL backend (Qualcomm Adreno)" ON)
option(MY_LLAMA_VULKAN "Build the Vulkan backend" ON)

# ── 後端以動態函式庫形式建置（GGML_BACKEND_DL）──────────────────────────────
# 每個後端是獨立的 .so，執行時才 dlopen：
#   - CPU 會建好幾個變體（armv8.0 / 8.2+dotprod / 8.6+i8mm / 9.x+SVE2…），
#     執行時挑這支手機支援的最快那一個；
#   - 沒有 OpenCL 驅動的手機，libggml-opencl.so 載入失敗就略過，不會讓整個 App 閃退。
set(BUILD_SHARED_LIBS ON CACHE BOOL "" FORCE)
set(GGML_BACKEND_DL ON CACHE BOOL "" FORCE)
set(GGML_CPU_ALL_VARIANTS ON CACHE BOOL "" FORCE)
set(GGML_NATIVE OFF CACHE BOOL "" FORCE)

set(LLAMA_BUILD_COMMON OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_SERVER OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_APP OFF CACHE BOOL "" FORCE)
set(GGML_LLAMAFILE OFF CACHE BOOL "" FORCE)
set(GGML_OPENMP OFF CACHE BOOL "" FORCE)
set(GGML_METAL OFF CACHE BOOL "" FORCE)
set(GGML_CUDA OFF CACHE BOOL "" FORCE)
set(GGML_CURL OFF CACHE BOOL "" FORCE)

if(ANDROID_ABI STREQUAL "arm64-v8a")
    set(GGML_SYSTEM_ARCH "ARM" CACHE STRING "" FORCE)
    set(GGML_CPU_KLEIDIAI OFF CACHE BOOL "" FORCE)
    set(GGML_OPENCL ${MY_LLAMA_OPENCL} CACHE BOOL "" FORCE)
    set(GGML_VULKAN ${MY_LLAMA_VULKAN} CACHE BOOL "" FORCE)
elseif(ANDROID_ABI STREQUAL "x86_64")
    # 模擬器：只用 CPU。模擬器的 GPU 是轉接到電腦顯卡，跑 llama.cpp 不可靠，也沒有加速意義。
    set(GGML_SYSTEM_ARCH "x86" CACHE STRING "" FORCE)
    set(GGML_CPU_KLEIDIAI OFF CACHE BOOL "" FORCE)
    set(GGML_OPENCL OFF CACHE BOOL "" FORCE)
    set(GGML_VULKAN OFF CACHE BOOL "" FORCE)
else()
    message(FATAL_ERROR "Unsupported ABI: ${ANDROID_ABI}")
endif()
message(STATUS "my_llama_plugin ${ANDROID_ABI}: OpenCL=${GGML_OPENCL} Vulkan=${GGML_VULKAN}")

include(${CMAKE_CURRENT_SOURCE_DIR}/gpu_deps.cmake)

# 2. 引入 llama.cpp 官方寫好的 CMake 邏輯
add_subdirectory(${LLAMA_SRC_DIR} llama_cpp_build)

if (GGML_VULKAN)
    target_include_directories(ggml-vulkan PRIVATE ${MY_LLAMA_SPIRV_INCLUDE_DIR})
endif()

# 把建出來的後端模組清單交給 JNI 橋樑，執行時逐一 dlopen（見 llama_bridge.cpp）。
# 不用 ggml_backend_load_all_from_path：它要掃描 nativeLibraryDir，
# 但現代 APK 預設不解壓 .so（extractNativeLibs=false），那個資料夾是空的。
set(MY_LLAMA_CPU_MODULES "")
set(MY_LLAMA_GPU_MODULES "")
# GGML_AVAILABLE_BACKENDS 是 cache 變數，切換選項後可能留有舊項目，只收這次真的有的 target。
set(MY_LLAMA_BACKEND_TARGETS "")
foreach(_backend ${GGML_AVAILABLE_BACKENDS})
    if (TARGET ${_backend})
        list(APPEND MY_LLAMA_BACKEND_TARGETS ${_backend})
    endif()
endforeach()
foreach(_backend ${MY_LLAMA_BACKEND_TARGETS})
    if (_backend MATCHES "^ggml-cpu")
        string(APPEND MY_LLAMA_CPU_MODULES "\"lib${_backend}.so\",")
    elseif (_backend MATCHES "^ggml-(opencl|vulkan)$")
        string(APPEND MY_LLAMA_GPU_MODULES "\"lib${_backend}.so\",")
    endif()
endforeach()
message(STATUS "CPU modules: ${MY_LLAMA_CPU_MODULES}")
message(STATUS "GPU modules: ${MY_LLAMA_GPU_MODULES}")

# 3. 編譯我們寫給 Android 的 JNI 橋樑
add_library(my_llama_plugin SHARED
    llama_bridge.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../../ios/Classes/LlamaEngine.cpp
)

target_include_directories(my_llama_plugin PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../../ios/Classes
)

target_compile_definitions(my_llama_plugin PRIVATE
    "MY_LLAMA_CPU_MODULES=${MY_LLAMA_CPU_MODULES}"
    "MY_LLAMA_GPU_MODULES=${MY_LLAMA_GPU_MODULES}"
)

# 後端模組由 my_llama_plugin 在執行時 dlopen，沒有連結關係；
# 這裡加上建置相依，確保 Gradle 建 my_llama_plugin 時一併建出所有模組。
foreach(_backend ${MY_LLAMA_BACKEND_TARGETS})
    add_dependencies(my_llama_plugin ${_backend})
endforeach()

# 4. 將 llama.cpp 連結到我們的橋樑上
target_link_libraries(my_llama_plugin llama ggml ggml-base android log dl)

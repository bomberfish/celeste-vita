cmake_minimum_required(VERSION 3.20)
project(vnz_vita C)
set(CMAKE_C_STANDARD 99)

if(NOT DEFINED VITASDK)
    message(FATAL_ERROR "Configure with the VitaSDK CMAKE_TOOLCHAIN_FILE")
endif()
include("${VITASDK}/share/vita.cmake")
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(VV_VITA_IMAGE "" CACHE FILEPATH "Validated MeP packet-batch decoder ELF")
if(NOT EXISTS "${VV_VITA_IMAGE}")
    message(FATAL_ERROR "Set VV_VITA_IMAGE to the packet-batch decoder ELF")
endif()

# Scope VitaSDK's export flags so they cannot leak into the client module.
function(vv_create_self)
    vita_create_self(${ARGV})
endfunction()

add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/worker_image.c"
    COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/../tools/embed-image.py"
        "${VV_VITA_IMAGE}" "${CMAKE_CURRENT_BINARY_DIR}/worker_image.c"
    DEPENDS "${VV_VITA_IMAGE}" ../tools/embed-image.py ../tools/check-image.py
    VERBATIM)

add_executable(venezia_worker provider.c worker.c worker_queue.c engine.c
    "${CMAKE_CURRENT_BINARY_DIR}/worker_image.c")
target_compile_definitions(venezia_worker PRIVATE VV_ENABLE_PACKET_BATCH=1)
target_include_directories(venezia_worker PRIVATE ../include .)
# Concurrent kernel code must not use compiler-generated VFP or NEON.
target_compile_options(venezia_worker PRIVATE
    -Wall -Wextra -Werror -O2 -fstack-usage -mgeneral-regs-only)
target_link_options(venezia_worker PRIVATE -nostdlib -Wl,-e,module_start)
target_link_libraries(venezia_worker taihenForKernel_stub taihenModuleUtils_stub
    SceIofilemgrForDriver_stub SceSysclibForDriver_stub SceSysmemForDriver_stub
    SceCpuForDriver_stub SceThreadmgrForDriver_stub SceProcessmgrForDriver_stub
    SceProcEventForDriver_stub gcc)
vv_create_self(worker-provider.skprx venezia_worker
    UNSAFE CONFIG "${CMAKE_CURRENT_SOURCE_DIR}/provider.yml")
vita_create_stubs(worker-stubs venezia_worker
    "${CMAKE_CURRENT_SOURCE_DIR}/provider.yml" KERNEL)

add_executable(venezia_worker_shim worker_shim.c)
target_include_directories(venezia_worker_shim PRIVATE ../include .)
target_compile_options(venezia_worker_shim PRIVATE -Wall -Wextra -Werror -O2)
target_link_options(venezia_worker_shim PRIVATE -nostdlib -Wl,-e,module_start)
add_dependencies(venezia_worker_shim worker-stubs)
target_link_libraries(venezia_worker_shim
    "${CMAKE_CURRENT_BINARY_DIR}/libVvWorkerProvider_stub.a")
vv_create_self(worker-client.suprx venezia_worker_shim
    UNSAFE CONFIG "${CMAKE_CURRENT_SOURCE_DIR}/shim.yml")

add_library(vnz_vita_client STATIC client.c modules.c)
target_include_directories(vnz_vita_client PUBLIC ../include .)
target_compile_options(vnz_vita_client PRIVATE -Wall -Wextra -Werror -O2)
target_link_libraries(vnz_vita_client PUBLIC taihen_stub SceLibKernel_stub)

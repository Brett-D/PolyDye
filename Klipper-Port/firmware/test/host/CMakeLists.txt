# Plain-C unit tests for firmware code that has no hardware dependencies.
#   cmake -S firmware/test/host -B build-host && cmake --build build-host && ctest --test-dir build-host
cmake_minimum_required(VERSION 3.16)
project(polydye_host_tests C)

set(CMAKE_C_STANDARD 11)
add_compile_options(-Wall -Wextra -Werror)
enable_testing()

set(FW ${CMAKE_CURRENT_SOURCE_DIR}/../..)

add_executable(test_config_parse test_config_parse.c ${FW}/components/appconfig/config_parse.c)
target_include_directories(test_config_parse PRIVATE ${FW}/components/appconfig/include)
add_test(NAME config_parse COMMAND test_config_parse)

set(PC ${FW}/components/printcart)
add_executable(test_printcart test_printcart.c
               ${PC}/printcart_genwaveform.c ${PC}/printcart_templates.c ${PC}/printcart_template.c
               ${PC}/printcart_check.c ${PC}/printcart_patterns.c ${PC}/printcart_clock.c)
target_include_directories(test_printcart PRIVATE ${PC}/include ${PC})
add_test(NAME printcart COMMAND test_printcart)

# Klipper MCU protocol: tables and data dictionary are generated from kl_messages.py.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(KL ${FW}/components/klipperlink)
set(KL_GEN ${CMAKE_CURRENT_BINARY_DIR}/klgen)
file(MAKE_DIRECTORY ${KL_GEN})
add_custom_command(
    OUTPUT ${KL_GEN}/kl_generated.c ${KL_GEN}/kl_generated.h ${KL_GEN}/kl_dict.json
    COMMAND ${Python3_EXECUTABLE} ${KL}/gen_dict.py --version host-test --out-c ${KL_GEN}/kl_generated.c
            --out-h ${KL_GEN}/kl_generated.h --dict-json ${KL_GEN}/kl_dict.json
    DEPENDS ${KL}/gen_dict.py ${KL}/kl_messages.py)
add_library(klipperlink STATIC ${KL}/kl_core.c ${KL}/kl_polydye.c ${KL_GEN}/kl_generated.c)
target_include_directories(klipperlink PUBLIC ${KL}/include ${KL_GEN})

add_executable(test_klipperlink test_klipperlink.c)
target_link_libraries(test_klipperlink klipperlink)
add_test(NAME klipperlink COMMAND test_klipperlink)

# The protocol core's own tests (framing, damaged, lost, duplicate and out-of-order blocks, VLQ, identify, shutdown,
# clock and stats), with stub polydye handlers, and the generator's tests.
set(KLT ${KL}/test)
add_executable(test_klipperlink_core ${KLT}/test_main.c ${KLT}/harness.c ${KLT}/test_codec.c ${KLT}/test_framing.c
               ${KLT}/test_dispatch.c ${KLT}/test_timing.c ${KLT}/stub_polydye.c ${KL}/kl_core.c ${KL_GEN}/kl_generated.c)
target_include_directories(test_klipperlink_core PRIVATE ${KL}/include ${KL_GEN} ${KLT})
add_test(NAME klipperlink_core COMMAND test_klipperlink_core)
add_test(NAME klipperlink_gen COMMAND ${Python3_EXECUTABLE} ${KLT}/test_gen_dict.py --spec ${KL}/kl_messages.py)

# Reference data for the logic-analyzer tools (tools/la_check.py, tools/sigrok-decoder/polydye), from the firmware's
# waveform code. The reference module in the repository must match what la_ref prints.
add_executable(la_ref la_ref.c ${PC}/printcart_genwaveform.c ${PC}/printcart_templates.c ${PC}/printcart_template.c)
target_include_directories(la_ref PRIVATE ${PC}/include ${PC} ${FW}/main ${CMAKE_CURRENT_SOURCE_DIR}/stub)
target_link_libraries(la_ref klipperlink)
set(LA_TOOLS ${FW}/../tools)
add_test(NAME la_reference COMMAND ${CMAKE_COMMAND} -DLA_REF=$<TARGET_FILE:la_ref>
         -DREFERENCE=${LA_TOOLS}/sigrok-decoder/polydye/reference.py -P ${CMAKE_CURRENT_SOURCE_DIR}/la_ref_check.cmake)
# The capture checker and the decoder against synthetic captures of la_ref's waveforms (needs numpy; the decoder
# test also needs sigrok-cli and is skipped without it).
execute_process(COMMAND ${Python3_EXECUTABLE} -c "import numpy" RESULT_VARIABLE NUMPY_MISSING OUTPUT_QUIET ERROR_QUIET)
if(NUMPY_MISSING)
    message(STATUS "numpy not found: skipping the la_check tests")
else()
    add_test(NAME la_check COMMAND ${Python3_EXECUTABLE} ${LA_TOOLS}/test_la_check.py --la-ref $<TARGET_FILE:la_ref>)
endif()

# Simulated PolyDye MCU on a pseudo-terminal, for the klippy integration test (firmware/test/klippy).
if(UNIX)
    add_executable(kl_sim kl_sim.c ${PC}/printcart_clock.c ${PC}/printcart_templates.c ${PC}/printcart_template.c
                   ${PC}/printcart_patterns.c ${PC}/printcart_genwaveform.c)
    target_include_directories(kl_sim PRIVATE ${PC}/include ${PC})
    target_link_libraries(kl_sim klipperlink)
endif()

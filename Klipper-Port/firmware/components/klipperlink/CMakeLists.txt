# The dispatch tables and Klipper data dictionary are generated from kl_messages.py at configure time, so the
# header exists before any component that includes klipperlink.h is compiled.
idf_build_get_property(python PYTHON)
idf_build_get_property(project_ver PROJECT_VER)
set(gen_dir ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${gen_dir})
execute_process(
    COMMAND ${python} ${CMAKE_CURRENT_LIST_DIR}/gen_dict.py --version ${project_ver}
            --out-c ${gen_dir}/kl_generated.c --out-h ${gen_dir}/kl_generated.h
    RESULT_VARIABLE gen_result)
if(NOT gen_result EQUAL 0)
    message(FATAL_ERROR "klipperlink: gen_dict.py failed")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
             ${CMAKE_CURRENT_LIST_DIR}/gen_dict.py ${CMAKE_CURRENT_LIST_DIR}/kl_messages.py)

idf_component_register(SRCS "kl_core.c" "kl_polydye.c" "${gen_dir}/kl_generated.c"
                       INCLUDE_DIRS "include" "${gen_dir}")

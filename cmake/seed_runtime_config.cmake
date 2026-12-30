# Source defaults only fill files missing from a runtime directory.
file(GLOB_RECURSE defaults RELATIVE "${DEFAULT_CONFIG_DIR}" "${DEFAULT_CONFIG_DIR}/*")
foreach(relative IN LISTS defaults)
    if(NOT EXISTS "${RUNTIME_CONFIG_DIR}/${relative}")
        configure_file("${DEFAULT_CONFIG_DIR}/${relative}" "${RUNTIME_CONFIG_DIR}/${relative}" COPYONLY)
    endif()
endforeach()

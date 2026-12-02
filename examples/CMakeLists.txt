set(EXAMPLE_NAMES fork snake stopit hello_jmpbuf gdb_backtrace)

foreach(name IN LISTS EXAMPLE_NAMES)
    add_executable(example_${name} ${name}.c)
    target_compile_options(example_${name} PRIVATE -g)
    set_target_properties(example_${name} PROPERTIES
        OUTPUT_NAME ${name}
        EXCLUDE_FROM_ALL TRUE
    )
endforeach()

# Objective-C, and so Apple-only: the image is messaged through the host's
# libobjc, which the linker's selector pass registers its selectors with.
if(APPLE)
    add_executable(example_objc_hello objc_hello.m)
    target_compile_options(example_objc_hello PRIVATE -g -fobjc-arc)
    target_link_libraries(example_objc_hello PRIVATE "-framework Foundation")
    set_target_properties(example_objc_hello PROPERTIES
        OUTPUT_NAME objc_hello
        EXCLUDE_FROM_ALL TRUE
    )
    list(APPEND EXAMPLE_NAMES objc_hello)
endif()

add_custom_target(examples)
foreach(name IN LISTS EXAMPLE_NAMES)
    add_dependencies(examples example_${name})
endforeach()

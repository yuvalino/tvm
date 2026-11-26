# libtvm.a — core TVM library (no main)
add_library(tvm_static STATIC
    rmem.c
    ulinker.c
    tvm.c
    printf.c
)
set_source_files_properties(printf.c PROPERTIES COMPILE_OPTIONS -fvisibility=hidden)
set_target_properties(tvm_static PROPERTIES OUTPUT_NAME tvm)
target_include_directories(tvm_static PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(tvm_static PRIVATE -g -fPIC)
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    target_compile_options(tvm_static PRIVATE -Wno-unavailable-declarations)
endif()
target_link_libraries(tvm_static PRIVATE unicorn)

# tvm executable (not for iOS)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
    add_executable(tvm_exe main.c)
    set_target_properties(tvm_exe PROPERTIES OUTPUT_NAME tvm)
    target_link_libraries(tvm_exe PRIVATE tvm_static)
    # Only what TVM itself uses: a guest's own dependencies (libz, libiconv,
    # the frameworks curl's SecTrust verification uses, ...) are loaded by
    # the ulinker through the host as the guest names them (ulinker.c,
    # "Dependencies"). CoreFoundation stays on Darwin for TVM's
    # CFDictionaryApplyFunction, which calls the host's.
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_libraries(tvm_exe PRIVATE unicorn pthread util m crypt ${CMAKE_DL_LIBS})
        # -rdynamic for dladdr's names in panic stack traces (global functions
        # only; a static one is still `tvm + offset`, for addr2line). The hooks are
        # __tvm_ names (a guest's `name` is bound by the ulinker, from their
        # metadata), so no host library binds to one of TVM's functions.
        target_link_options(tvm_exe PRIVATE -rdynamic -Wl,--no-as-needed -pie)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        target_link_libraries(tvm_exe PRIVATE unicorn pthread m "-framework CoreFoundation")
    endif()
endif()

# libtvm.dylib — TVM runtime for Flutter app (Apple platforms).
# Pure export of TVM core; the app-side tvm_bindings.c dlsym's
# tvm_start from it.
if(CMAKE_SYSTEM_NAME STREQUAL "Darwin" OR CMAKE_SYSTEM_NAME STREQUAL "iOS")
    add_library(tvm_shared SHARED $<TARGET_OBJECTS:tvm_static>)
    set_target_properties(tvm_shared PROPERTIES
        OUTPUT_NAME tvm
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}"
        INSTALL_NAME_DIR "@rpath"
        C_VISIBILITY_PRESET default
    )
    # Objects come from tvm_static via TARGET_OBJECTS; only link the deps,
    # as for tvm_exe: nothing on the tools' behalf.
    target_link_libraries(tvm_shared PRIVATE unicorn pthread m "-framework CoreFoundation")
    set_target_properties(tvm_shared PROPERTIES EXCLUDE_FROM_ALL TRUE)
    # The apps embed it as libtvm.framework (see scripts/mkframework.sh)
    if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
        set(TVM_FRAMEWORK_PLATFORM ios)
    else()
        set(TVM_FRAMEWORK_PLATFORM macos)
    endif()
    add_custom_command(TARGET tvm_shared POST_BUILD
        COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/mkframework.sh ${TVM_FRAMEWORK_PLATFORM}
            dylib libtvm $<TARGET_FILE:tvm_shared> ${CMAKE_ARCHIVE_OUTPUT_DIRECTORY} ${CMAKE_OSX_DEPLOYMENT_TARGET}
        COMMENT "Wrapping libtvm.dylib in libtvm.framework"
    )
endif()

# startd — the VM's init, a service starter (startd.c). A program of the VM
# like the tools: the CLI initrd holds the executable at /tvm/bin/startd, the
# Flutter apps load it as libstartd.framework through a launcher stub
# (add_shared_lib / add_launcher, third_party/CMakeLists.txt; their variables
# are that directory's, so they are set here too).
add_executable(startd_exe startd.c)
set_target_properties(startd_exe PROPERTIES
    OUTPUT_NAME startd
    POSITION_INDEPENDENT_CODE ON
    EXCLUDE_FROM_ALL TRUE
)
target_compile_options(startd_exe PRIVATE -g -Wall)
set(LIB_OUT ${CMAKE_ARCHIVE_OUTPUT_DIRECTORY})
set(BIN_OUT ${CMAKE_RUNTIME_OUTPUT_DIRECTORY})
set(SCRIPTS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../scripts)
set(LAUNCHER_SRC ${SCRIPTS_DIR}/launcher.c)
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(TVM_FRAMEWORK_PLATFORM ios)
else()
    set(TVM_FRAMEWORK_PLATFORM macos)
endif()
add_shared_lib(startd startd_exe $<TARGET_FILE:startd_exe>)
add_launcher(startd)

# tests (not for iOS)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
    add_executable(test_tvm tests/test_tvm.c)
    target_compile_options(test_tvm PRIVATE -g)
    # test_tvm runs under the emulator, whose x86 decoder has no AVX; compilers
    # that default higher (Ubuntu 26.04's amd64v3 gcc is x86-64-v3) emit ymm
    # stores it stops on (UC_ERR_INSN_INVALID).
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
        target_compile_options(test_tvm PRIVATE -march=x86-64)
    endif()
    target_link_libraries(test_tvm PRIVATE pthread)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_libraries(test_tvm PRIVATE util)
    endif()
    set_target_properties(test_tvm PROPERTIES EXCLUDE_FROM_ALL TRUE)

    add_executable(test_rmem rmem.c tests/test_rmem.c)
    target_include_directories(test_rmem PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_options(test_rmem PRIVATE -g)
    target_link_libraries(test_rmem PRIVATE pthread)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_options(test_rmem PRIVATE -rdynamic)
    endif()
    set_target_properties(test_rmem PROPERTIES EXCLUDE_FROM_ALL TRUE)

    add_custom_target(tests DEPENDS test_tvm test_rmem)
endif() # NOT iOS

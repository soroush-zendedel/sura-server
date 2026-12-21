# Only instrument targets defined here, never the vendored engine.
set(SURA_DIAGNOSTIC "" CACHE STRING "Optional instrumentation for project code")
set_property(CACHE SURA_DIAGNOSTIC PROPERTY STRINGS "" address undefined thread coverage profile)
if(SURA_DIAGNOSTIC)
    if(SURA_DIAGNOSTIC MATCHES "^(address|undefined|thread)$")
        set(flags -fsanitize=${SURA_DIAGNOSTIC} -fno-omit-frame-pointer -fno-sanitize-recover=all)
    elseif(SURA_DIAGNOSTIC STREQUAL "coverage")
        set(flags --coverage)
    elseif(SURA_DIAGNOSTIC STREQUAL "profile")
        set(flags -fno-omit-frame-pointer)
    else()
        message(FATAL_ERROR "Unknown SURA_DIAGNOSTIC: ${SURA_DIAGNOSTIC}")
    endif()
    get_property(local_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
    foreach(target IN LISTS local_targets)
        get_target_property(kind ${target} TYPE)
        if(kind MATCHES "^(EXECUTABLE|STATIC_LIBRARY)$")
            target_compile_options(${target} PRIVATE ${flags})
            if(kind STREQUAL "EXECUTABLE")
                target_link_options(${target} PRIVATE ${flags})
            endif()
        endif()
    endforeach()
endif()

file(GLOB_RECURSE owned_sources CONFIGURE_DEPENDS
    "${PROJECT_SOURCE_DIR}/src/*.cpp" "${PROJECT_SOURCE_DIR}/tests/*.cpp")
file(GLOB_RECURSE owned_headers CONFIGURE_DEPENDS
    "${PROJECT_SOURCE_DIR}/src/*.hpp" "${PROJECT_SOURCE_DIR}/include/*.hpp"
    "${PROJECT_SOURCE_DIR}/tests/*.hpp")
find_program(SURA_FORMAT NAMES clang-format-18 clang-format)
if(SURA_FORMAT)
    add_custom_target(format COMMAND ${SURA_FORMAT} -i ${owned_sources} ${owned_headers} VERBATIM)
    add_custom_target(format-check
        COMMAND ${SURA_FORMAT} --dry-run --Werror ${owned_sources} ${owned_headers} VERBATIM)
endif()

find_program(SURA_TIDY NAMES clang-tidy-18 clang-tidy)
if(SURA_TIDY AND CMAKE_EXPORT_COMPILE_COMMANDS AND BUILD_TESTING)
    add_custom_target(lint
        COMMAND ${SURA_TIDY} -quiet -p ${PROJECT_BINARY_DIR} ${owned_sources}
        WORKING_DIRECTORY ${PROJECT_SOURCE_DIR} VERBATIM)
endif()

find_package(Doxygen QUIET)
if(DOXYGEN_FOUND)
    set(DOXYGEN_GENERATE_LATEX NO)
    set(DOXYGEN_HAVE_DOT NO)
    set(DOXYGEN_WARN_AS_ERROR YES)
    set(DOXYGEN_QUIET YES)
    set(DOXYGEN_FILE_PATTERNS "*.hpp")
    set(DOXYGEN_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/api")
    doxygen_add_docs(docs include/sura-server)
endif()

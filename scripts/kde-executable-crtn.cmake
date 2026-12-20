# Inject only through CMAKE_PROJECT_TOP_LEVEL_INCLUDES for KDE target builds.
# mlibc's crtn.o is an executable startup epilogue and must not be linked into
# shared or module libraries.
if(NOT DEFINED KDE_OS_EXECUTABLE_CRTN OR KDE_OS_EXECUTABLE_CRTN STREQUAL "")
    return()
endif()
if(NOT EXISTS "${KDE_OS_EXECUTABLE_CRTN}")
    message(FATAL_ERROR "KDE_OS_EXECUTABLE_CRTN is missing: ${KDE_OS_EXECUTABLE_CRTN}")
endif()

function(kde_os_attach_executable_crtn _dir)
    get_directory_property(_targets DIRECTORY "${_dir}" BUILDSYSTEM_TARGETS)
    foreach(_target IN LISTS _targets)
        get_target_property(_type "${_target}" TYPE)
        if(_type STREQUAL "EXECUTABLE")
            set_property(TARGET "${_target}" APPEND PROPERTY LINK_LIBRARIES "${KDE_OS_EXECUTABLE_CRTN}")
        endif()
    endforeach()
    get_directory_property(_subdirs DIRECTORY "${_dir}" SUBDIRECTORIES)
    foreach(_subdir IN LISTS _subdirs)
        kde_os_attach_executable_crtn("${_subdir}")
    endforeach()
endfunction()

cmake_language(DEFER CALL kde_os_attach_executable_crtn "${CMAKE_SOURCE_DIR}")

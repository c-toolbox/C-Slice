#
# Copyright: 2026 Erik Sundén
# SPDX-License-Identifier: GPL-3.0-or-later
#

set(TARGET_NAME C-Slice)
set(CSLICE_VERSION_MAJOR 1)
set(CSLICE_VERSION_MINOR 2)
set(CSLICE_VERSION_PATCH 0)
#set(CSLICE_VERSION_PR_NAME "Beta")
#set(CSLICE_VERSION_PR_VERS 1)

qt_add_executable(${TARGET_NAME})
set_compile_options(${TARGET_NAME})

set(CSLICE_SOURCE_FILES
    utils/domegrid.cpp
    utils/domegrid.h
    utils/imagesequenceutils.cpp
    utils/imagesequenceutils.h
    utils/pathstrings.h
    utils/planegrid.cpp
    utils/planegrid.h
    utils/spheregrid.cpp
    utils/spheregrid.h
    main.cpp
    ffmpegprobe.cpp
    ffmpegprobe.h
    mpvvideo.cpp
    mpvvideo.h
    mpvpreviewitem.cpp
    mpvpreviewitem.h
    sliceapplication.cpp
    sliceapplication.h
    slicecaptureoutput.cpp
    slicecaptureoutput.h
    slicecodecsettings.cpp
    slicecodecsettings.h
    slicecontroller.cpp
    slicecontroller.h
    slicecudatransfer.cpp
    slicecudatransfer.h
    sliceencoder.cpp
    sliceencoder.h
    sliceencodingconfig.cpp
    sliceencodingconfig.h
    sliceimageloader.cpp
    sliceimageloader.h
    slicemedialoader.h
    slicenode.cpp
    slicenode.h
    sliceoutputpathconfig.cpp
    sliceoutputpathconfig.h
    slicerenderer.cpp
    slicerenderer.h
    slicevideoloader.cpp
    slicevideoloader.h
    slicetypes.h
    slicewuffs.cpp
    slicewuffs.h
    sliceyuvconverter.cpp
    sliceyuvconverter.h
    worksignal.h
    settings/slicesettings.kcfg
    settings/slicesettings.kcfgc
    jobqueue/slicequeuemodel.cpp
    jobqueue/slicequeuemodel.h
)

set(CSLICE_WUFFS_ROOT "D:/Google/wuffs" CACHE PATH "Path to the Wuffs source checkout used by C-Slice")
set(CSLICE_WUFFS_RELEASE_DIR "${CSLICE_WUFFS_ROOT}/release/c")
if(NOT EXISTS "${CSLICE_WUFFS_RELEASE_DIR}/wuffs-unsupported-snapshot.c")
    message(FATAL_ERROR "C-Slice requires Wuffs at CSLICE_WUFFS_ROOT; expected ${CSLICE_WUFFS_RELEASE_DIR}/wuffs-unsupported-snapshot.c")
endif()

target_sources(${TARGET_NAME}
    PRIVATE
    ${CSLICE_SOURCE_FILES}
    ../data/presets/default.conf
    ../data/images/images.qrc
    ../data/images/icon.rc
)

source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} PREFIX "Cpp" FILES ${CSLICE_SOURCE_FILES})

# The queue list model is shared with C-Job (sources in cjob/); build the same file
set(CSLICE_SHARED_SOURCE_FILES
    cjob/src/jobqueue/jobqueuemodel.cpp
    cjob/src/jobqueue/jobqueuemodel.h
)
target_sources(${TARGET_NAME} PRIVATE ${CSLICE_SHARED_SOURCE_FILES})
source_group("Cpp/shared" FILES ${CSLICE_SHARED_SOURCE_FILES})

find_package(QT NAMES Qt6)
if(${QT_VERSION_MAJOR} GREATER_EQUAL 6 AND ${QT_VERSION_MINOR} GREATER_EQUAL 8)
    qt_standard_project_setup(REQUIRES 6.8)
else()
    qt_standard_project_setup(REQUIRES 6.5)
endif()
qt_policy(SET QTP0001 NEW)
if(Qt6_VERSION VERSION_GREATER_EQUAL 6.8.0)
    qt_policy(SET QTP0004 NEW)
endif()

# The queue list is shared with C-Job, like its model
set(CSLICE_QML_FILES
    qml/AudioMuxerDialog.qml
    qml/EncodingConfigDialog.qml
    qml/Main.qml
    qml/OutputPathConfigDialog.qml
    qml/SettingsDialog.qml
    cjob/src/qml/JobQueueView.qml
)

if(CSLICE_FAST_QML_BUILD)
    foreach(QML_FILE ${CSLICE_QML_FILES})
        set_source_files_properties(${QML_FILE} PROPERTIES
            QT_QML_SKIP_QMLLINT TRUE
            QT_QML_SKIP_CACHEGEN TRUE
        )
    endforeach()
endif()

if(Qt6_VERSION VERSION_GREATER_EQUAL 6.8.0)
    qt_policy(SET QTP0004 NEW)
endif()

qt_add_qml_module(${TARGET_NAME}
    URI org.ctoolbox.cslice
    QML_FILES
    ${CSLICE_QML_FILES}
)
get_target_property(_qt_core_target_type Qt6::Core TYPE)
if(_qt_core_target_type STREQUAL "STATIC_LIBRARY")
    qt_import_qml_plugins(${TARGET_NAME})
else()
    set_target_properties(${TARGET_NAME} PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
endif()
ecm_find_qmlmodule(org.kde.kirigami REQUIRED)

source_group(Qml FILES ${CSLICE_QML_FILES})

kconfig_add_kcfg_files(${TARGET_NAME} GENERATE_MOC settings/slicesettings.kcfgc)

target_include_directories(${TARGET_NAME} PRIVATE ${FFMPEG_INCLUDE_DIRS})

find_package(glm REQUIRED)
find_package(OpenGL REQUIRED)

find_package(Libmpv REQUIRED MODULE)

set(TARGET_LIBRARIES
    Qt6::Core
    Qt6::Gui
    Qt6::Qml
    Qt6::Quick
    Qt6::QuickControls2

    KF6::ColorScheme
    KF6::ConfigCore
    KF6::ConfigGui
    KF6::CoreAddons
    KF6::I18n
    KF6::IconThemes
    KF6::Kirigami

    sgct::sgct
    glm::glm
    OpenGL::GL

    ${FFMPEG_LIBRARIES}
    Libmpv::Libmpv
)

if(WIN32)
    list(APPEND TARGET_LIBRARIES opengl32)
endif()

if(MSVC)
    target_compile_options(${TARGET_NAME} PRIVATE
        /utf-8
        /wd26439
        /wd26444
        /wd26495
        /wd26813
        /wd4702
        /wd4828
        /experimental:external /external:anglebrackets /external:templates- /external:W0
    )

if(${QT_VERSION_MAJOR} GREATER_EQUAL 6 AND ${QT_VERSION_MINOR} GREATER_EQUAL 8)
    #set_target_properties(all_aotstats PROPERTIES FOLDER ${AUTO_TARGET_NAME})
    set_target_properties(${TARGET_NAME}_copy_qml PROPERTIES FOLDER ${AUTO_TARGET_NAME})
    set_target_properties(${TARGET_NAME}_copy_res PROPERTIES FOLDER ${AUTO_TARGET_NAME})
endif()
    set_target_properties(all_qmltyperegistrations PROPERTIES FOLDER ${AUTO_TARGET_NAME})
    set_target_properties(${TARGET_NAME}_automoc_json_extraction PROPERTIES FOLDER ${AUTO_TARGET_NAME})
    #set_target_properties(${TARGET_NAME}_other_files PROPERTIES FOLDER ${AUTO_TARGET_NAME})
    set_target_properties(${TARGET_NAME}_qmltyperegistration PROPERTIES FOLDER ${AUTO_TARGET_NAME})
    set_target_properties(${TARGET_NAME}_tooling PROPERTIES FOLDER ${AUTO_TARGET_NAME})
    set_target_properties(fetch-translations PROPERTIES FOLDER "External")

endif()

if(WIN32)
    set_target_properties(${TARGET_NAME} PROPERTIES WIN32_EXECUTABLE TRUE)
endif()

if(MSVC)
    # UTF-8 process code page: paths with å, ä, ö (and any other character) reach
    # SGCT, FFmpeg, mpv and the C runtime intact. See cmake/utf8.manifest.
    target_sources(${TARGET_NAME} PRIVATE ${PROJECT_SOURCE_DIR}/cmake/utf8.manifest)
endif()

option(SGCT_SPOUT_SUPPORT "SGCT Spout support" OFF)
option(SGCT_NDI_SUPPORT "SGCT NDI Support" OFF)
option(SGCT_BUILD_TESTS "Build SGCT tests" OFF)
option(SGCT_BUILD_CALIBRATOR "Build the SGCT calibrator application" OFF)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build shared libraries" FORCE)
# SGCT links MINIZIP::minizip, which vcpkg's minizip port only provides from 1.3.2
find_package(minizip CONFIG REQUIRED)
if(NOT TARGET MINIZIP::minizip AND NOT TARGET MINIZIP::minizipstatic AND TARGET unofficial::minizip::minizip)
    add_library(MINIZIP::minizip INTERFACE IMPORTED GLOBAL)
    target_link_libraries(MINIZIP::minizip INTERFACE unofficial::minizip::minizip)
endif()
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/sgct)

# The C-Slice encoder must compile against the same FFmpeg headers that it links to.
# Put the selected FFmpeg include directory before vcpkg/Craft/SGCT transitive includes.
# Craft ships its own (older) FFmpeg headers in its include dir, which otherwise
# shadows the FFmpeg we link and silently breaks the ABI (enum values, struct layout).
if(NOT CSLICE_FFMPEG_INCLUDE_DIR)
    set(CSLICE_FFMPEG_INCLUDE_DIR ${FFMPEG_INCLUDE_DIRS})
endif()
target_include_directories(${TARGET_NAME} BEFORE PRIVATE ${CSLICE_FFMPEG_INCLUDE_DIR})

# NVENC can encode straight from OpenGL textures when the headers that FFmpeg itself uses for CUDA
# (nv-codec-headers) are available. Without them the frames take a detour through main memory.
find_path(CSLICE_FFNVCODEC_INCLUDE_DIR ffnvcodec/dynlink_loader.h HINTS ${CSLICE_FFMPEG_INCLUDE_DIR})
if(CSLICE_FFNVCODEC_INCLUDE_DIR)
    target_include_directories(${TARGET_NAME} PRIVATE ${CSLICE_FFNVCODEC_INCLUDE_DIR})
    target_compile_definitions(${TARGET_NAME} PRIVATE CSLICE_HAS_CUDA_INTEROP=1)
endif()
target_include_directories(${TARGET_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../src ${CSLICE_WUFFS_RELEASE_DIR} ${Libmpv_INCLUDE_DIRS})
target_link_libraries(${TARGET_NAME} PRIVATE ${TARGET_LIBRARIES})
# A static SGCT only links the stb_image declarations; the executable provides the implementation
if(NOT BUILD_SHARED_LIBS)
    find_package(stbimage CONFIG REQUIRED)
    target_link_libraries(${TARGET_NAME} PRIVATE unofficial::stbimage::stbimage-read-impl)
endif()
target_compile_features(${TARGET_NAME} PRIVATE cxx_std_23)
target_compile_definitions(${TARGET_NAME} PRIVATE $<$<OR:$<CONFIG:Debug>,$<CONFIG:RelWithDebInfo>>:QT_QML_DEBUG>)
if(DEFINED CSLICE_VERSION_PR_NAME AND DEFINED CSLICE_VERSION_PR_VERS)
    target_compile_definitions(${TARGET_NAME} PUBLIC CSLICE_VERSION="${CSLICE_VERSION_MAJOR}.${CSLICE_VERSION_MINOR}.${CSLICE_VERSION_PATCH} ${CSLICE_VERSION_PR_NAME} ${CSLICE_VERSION_PR_VERS}")
    set(CSLICE_PACKNAME "${TARGET_NAME}_${CSLICE_VERSION_MAJOR}_${CSLICE_VERSION_MINOR}_${CSLICE_VERSION_PATCH}_${CSLICE_VERSION_PR_NAME}_${CSLICE_VERSION_PR_VERS}")
else()
    target_compile_definitions(${TARGET_NAME} PUBLIC CSLICE_VERSION="${CSLICE_VERSION_MAJOR}.${CSLICE_VERSION_MINOR}.${CSLICE_VERSION_PATCH}")
    set(CSLICE_PACKNAME "${TARGET_NAME}_${CSLICE_VERSION_MAJOR}_${CSLICE_VERSION_MINOR}_${CSLICE_VERSION_PATCH}")
endif()

configure_file(../help/CSlice_Pack_Installer.nsi.in ../help/CSlice_Pack_Installer.nsi @ONLY)
configure_file(../help/CSlice_Pack_Zip.bat.in ../help/CSlice_Pack_Zip.bat @ONLY)

if(BUILD_CRAFTKIT)
    set(CRAFTKIT_PACKNAME "C-Raftkit_${CSLICE_VERSION_MAJOR}_${CSLICE_VERSION_MINOR}_${CSLICE_VERSION_PATCH}")
    configure_file(../help/Craftkit_Pack_Installer.nsi.in ../help/Craftkit_Pack_Installer.nsi @ONLY)
    configure_file(../help/Craftkit_Pack_Zip.bat.in ../help/Craftkit_Pack_Zip.bat @ONLY)
endif()

target_compile_definitions(${TARGET_NAME} PUBLIC CSLICE_VERSION_MAJOR=${CSLICE_VERSION_MAJOR})
target_compile_definitions(${TARGET_NAME} PUBLIC CSLICE_VERSION_MINOR=${CSLICE_VERSION_MINOR})
target_compile_definitions(${TARGET_NAME} PUBLIC CSLICE_VERSION_PATCH=${CSLICE_VERSION_PATCH})

# Vulkan-based hardware encoders (for example apv_vulkan) are experimental and
# depend on driver support that is not always working, so they are opt-in.
option(CSLICE_ENABLE_VULKAN_ENCODERS "Expose Vulkan-based hardware encoders (e.g. apv_vulkan)" OFF)
if(CSLICE_ENABLE_VULKAN_ENCODERS)
    target_compile_definitions(${TARGET_NAME} PUBLIC CSLICE_ENABLE_VULKAN_ENCODERS=1)
endif()

# Non-release FFmpeg builds report an unhelpful git description (for example
# "N-126377-g55ef4167d") instead of a release number. When this variable is set
# its value is displayed as-is in the UI instead of the string reported by FFmpeg.
set(CSLICE_FFMPEG_VERSION_OVERRIDE "" CACHE STRING "Manual FFmpeg version label displayed as-is in the UI instead of the version reported by FFmpeg")
if(CSLICE_FFMPEG_VERSION_OVERRIDE)
    target_compile_definitions(${TARGET_NAME} PUBLIC CSLICE_FFMPEG_VERSION_OVERRIDE="${CSLICE_FFMPEG_VERSION_OVERRIDE}")
endif()

install(TARGETS ${TARGET_NAME} DESTINATION ${KDE_INSTALL_TARGETS_DEFAULT_ARGS})
install(DIRECTORY ../data/presets DESTINATION ${KDE_INSTALL_DATADIR}/${TARGET_NAME}/data FILES_MATCHING PATTERN "*.conf")

if(CSLICE_INSTALL_DEPENDENCIES)
    get_target_property(_qmake_executable Qt6::qmake IMPORTED_LOCATION)

    get_filename_component(_qt_bin_dir "${_qmake_executable}" DIRECTORY)
    get_filename_component(_qt_dir "${_qt_bin_dir}" DIRECTORY)
    get_filename_component(_ffmpeg_bin_dir "${AVUTIL_LIBRARIES}" DIRECTORY)

    install(CODE "set(QT_BIN_DIR \"${_qt_bin_dir}\")")

    option(CSLICE_INSTALL_PLUGINS_FROM_CRAFT "Copy complete plugins folder for Qt/KDE" ON)   
    if(CSLICE_INSTALL_PLUGINS_FROM_CRAFT)
        install(CODE [[
            message("Copying Qt/KDE plugins folder")
        ]])
        install(DIRECTORY "${_qt_dir}/plugins" DESTINATION bin FILES_MATCHING PATTERN "*.dll")
    endif()

    option(CSLICE_INSTALL_QML_FROM_CRAFT "Copy complete qml folder for Qt/KDE" ON)
    if(CSLICE_INSTALL_QML_FROM_CRAFT)
        install(CODE [[
            message("Copying KDE qml folder")
        ]])
        #
        install(DIRECTORY "${_qt_dir}/qml" DESTINATION bin
            FILES_MATCHING PATTERN "*.dll")
        install(DIRECTORY "${_qt_dir}/qml" DESTINATION bin
            FILES_MATCHING PATTERN "*.qmltypes")
        install(DIRECTORY "${_qt_dir}/qml" DESTINATION bin
            FILES_MATCHING PATTERN "qmldir")
        install(DIRECTORY "${_qt_dir}/qml/org" DESTINATION bin/qml)
    endif()

    set_property(TARGET ${TARGET_NAME} PROPERTY VS_DEBUGGER_WORKING_DIRECTORY $<TARGET_FILE_DIR:${TARGET_NAME}>)
    if(WIN32 AND CSLICE_INSTALL_DEPENDENCIES)
        if(NOT CSLICE_FFMPEG_RUNTIME_DIR)
            set(CSLICE_FFMPEG_RUNTIME_DIR "${_ffmpeg_bin_dir}")
        endif()
        if(NOT CSLICE_FFMPEG_RUNTIME_DLLS)
            file(GLOB CSLICE_FFMPEG_RUNTIME_DLLS
                "${CSLICE_FFMPEG_RUNTIME_DIR}/av*.dll"
                "${CSLICE_FFMPEG_RUNTIME_DIR}/sw*.dll"
                "${CSLICE_FFMPEG_RUNTIME_DIR}/postproc*.dll")
        endif()
        set_property(TARGET ${TARGET_NAME} PROPERTY VS_DEBUGGER_ENVIRONMENT "PATH=${CSLICE_FFMPEG_RUNTIME_DIR};%PATH%")
        if(CSLICE_FFMPEG_RUNTIME_DLLS)
            add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    ${CSLICE_FFMPEG_RUNTIME_DLLS}
                    $<TARGET_FILE_DIR:${TARGET_NAME}>
                COMMENT "Copying selected C-Slice FFmpeg runtime DLLs")
        else()
            message(WARNING "No FFmpeg runtime DLLs found in '${CSLICE_FFMPEG_RUNTIME_DIR}'; set CSLICE_FFMPEG_RUNTIME_DLLS to copy them next to ${TARGET_NAME}")
        endif()
    endif()

    # The Visual C++ runtime of the compiler. The one in the Qt/KDE folder can be older, so it isn't copied.
    # An update of Visual Studio moves it to another folder, so the next build looks for it again
    if(NOT EXISTS "${MSVC_REDIST_DIR}")
        unset(MSVC_REDIST_DIR CACHE)
    endif()
    set(CMAKE_INSTALL_OPENMP_LIBRARIES TRUE) # Kirigami.dll and b2-1.dll need vcomp140.dll
    include(InstallRequiredSystemLibraries)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS})

    # Check if we are on Windows 11 (Build number 22000 or higher) or Windows 10 (Build number 10240 or higher)
    # OS_RELEASE is e.g. "10.0.26200"; Windows 11 still reports major version 10
    cmake_host_system_information(RESULT OS_RELEASE QUERY OS_RELEASE)

    if(OS_RELEASE VERSION_GREATER_EQUAL 10.0.22000)
        message("Windows 11 or above detected, recommended to copy all DLLS from path instead of using GET_RUNTIME_DEPENDENCIES")
        set(INSTALL_GRP FALSE)
        set(INSTALL_DFP TRUE)
    else()
        message("Windows 10 or below detected, recommended to use GET_RUNTIME_DEPENDENCIES instead of copying all DLLS from path")
        set(INSTALL_GRP TRUE)
        set(INSTALL_DFP FALSE)
    endif()

    option(CSLICE_INSTALL_GET_RUNTIME_DEPENDENCIES "When running INSTALL, look for dependencies with GET_RUNTIME_DEPENDENCIES and copy them" ${INSTALL_GRP})
    if(CSLICE_INSTALL_GET_RUNTIME_DEPENDENCIES)
        if(SGCT_SCALABLE_SUPPORT)
            set(_scalable_dir ${CMAKE_CURRENT_SOURCE_DIR}/sgct/ext/scalable)
        endif()
        set(MY_DEPENDENCY_PATHS ${_ffmpeg_bin_dir} ${_qt_bin_dir} ${_scalable_dir})
        # Transfer the values into the install script
        install(CODE "set(MY_DEPENDENCY_PATHS \"${MY_DEPENDENCY_PATHS}\")")
        install(CODE "set(MY_EXECUTABLES \"$<TARGET_FILE:${TARGET_NAME}>\" \"$<TARGET_FILE:C-Job>\" \"$<TARGET_FILE:C-Opy>\")")
        install(CODE "set(MY_EXECUTABLE_DIR \"$<TARGET_FILE_DIR:${TARGET_NAME}>\")")
        # Install dependencies
        install(CODE [[
            message("Looking for dependencies of C-Slice, C-Job, C-Opy and the copied Qt/KDE plugins")
            file(GLOB_RECURSE MY_PLUGINS "${CMAKE_INSTALL_PREFIX}/bin/plugins/*.dll" "${CMAKE_INSTALL_PREFIX}/bin/qml/*.dll")
            # Otherwise CMake 4.3 and newer warn about every DLL of Windows
            if(POLICY CMP0207)
                cmake_policy(SET CMP0207 NEW)
            endif()
            # The name of the Windows folder can be in upper case
            file(GET_RUNTIME_DEPENDENCIES
                EXECUTABLES ${MY_EXECUTABLES}
                MODULES ${MY_PLUGINS}
                PRE_EXCLUDE_REGEXES api-ms msvcp vcruntime concrt vcomp kernel32
                POST_EXCLUDE_REGEXES "^[A-Za-z]:[/\\][Ww][Ii][Nn][Dd][Oo][Ww][Ss][/\\]"
                CONFLICTING_DEPENDENCIES_PREFIX CONFLICTING_DEPENDENCIES
                RESOLVED_DEPENDENCIES_VAR RESOLVED_DEPENDENCIES
                UNRESOLVED_DEPENDENCIES_VAR UNRESOLVED_DEPENDENCIES
                DIRECTORIES ${MY_DEPENDENCY_PATHS}
            )
            # DLLs that were found in several folders are not in the resolved list. The one next to the
            # built C-Slice.exe is the version it was built with
            foreach(FILENAME ${CONFLICTING_DEPENDENCIES_FILENAMES})
                if(EXISTS "${MY_EXECUTABLE_DIR}/${FILENAME}")
                    set(DEPENDENCY "${MY_EXECUTABLE_DIR}/${FILENAME}")
                else()
                    list(GET CONFLICTING_DEPENDENCIES_${FILENAME} 0 DEPENDENCY)
                endif()
                list(APPEND RESOLVED_DEPENDENCIES "${DEPENDENCY}")
            endforeach()
            foreach(DEPENDENCY ${UNRESOLVED_DEPENDENCIES})
                message(WARNING "Could not find ${DEPENDENCY}")
            endforeach()
            message("Copying detected dependencies")
            foreach(DEPENDENCY ${RESOLVED_DEPENDENCIES})
                message("Copying ${DEPENDENCY}")
                file(INSTALL
                    DESTINATION "${CMAKE_INSTALL_PREFIX}/bin"
                    FILES "${DEPENDENCY}"
                )
            endforeach()
        ]])
    endif()

    option(CSLICE_INSTALL_DLLS_FROM_PATHS "When running INSTALL, copy all DLLS from CSLICE_INSTALL_DLLS_FROM_PATH_LIST to the INSTALL/bin folder" ${INSTALL_DFP})
    if(CSLICE_INSTALL_DLLS_FROM_PATHS)
        set(CIDFPL ${_qt_bin_dir} ${_ffmpeg_bin_dir})

        if(BUILD_WITH_VCPKG_SUPPORT)
            list(APPEND CIDFPL "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin")
        endif()
        if(SGCT_SCALABLE_SUPPORT)
            list(APPEND CIDFPL ${CMAKE_CURRENT_SOURCE_DIR}/sgct/ext/scalable)
        endif()

        set(CSLICE_INSTALL_DLLS_FROM_PATH_LIST ${CIDFPL} CACHE STRING "The paths where to look for DLL:s")

        # Install dependencies
        install(CODE "set(_all_dll_copy_paths \"${CSLICE_INSTALL_DLLS_FROM_PATH_LIST}\")")
        list(TRANSFORM CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS REPLACE "^.*/" "" OUTPUT_VARIABLE _runtime_dlls)
        list(APPEND _runtime_dlls vcamp140.dll vccorlib140.dll vcruntime140_threads.dll) # Nothing uses these
        install(CODE "set(_runtime_dlls \"${_runtime_dlls}\")")
        install(CODE [[
                message("Copying all DLL:s from CSLICE_INSTALL_DLLS_FROM_PATH_LIST to install folder")
                foreach(DLL_DIR ${_all_dll_copy_paths})
                    message("Looking for DLL:s in ${DLL_DIR}")
                    if(EXISTS "${DLL_DIR}")
                        file(GLOB DLL_FILES "${DLL_DIR}/*.dll")
                        foreach(DLL_FILE ${DLL_FILES})
                            get_filename_component(DLL_NAME "${DLL_FILE}" NAME)
                            string(TOLOWER "${DLL_NAME}" DLL_NAME)
                            list(FIND _runtime_dlls "${DLL_NAME}" RUNTIME_INDEX)
                            if(NOT RUNTIME_INDEX EQUAL -1)
                                continue()
                            endif()
                            message("Copying ${DLL_FILE}")
                            file(INSTALL
                                DESTINATION "${CMAKE_INSTALL_PREFIX}/bin"
                                FILES "${DLL_FILE}"
                            )
                        endforeach()
                    else()
                        message("Directory ${DLL_DIR} does not exist")
                    endif()
                endforeach()
            ]])
    endif()

endif()

# --- C-Job (sources kept in this repo under cjob/) ---
add_subdirectory(cjob/src)

# --- C-Opy (robocopy front-end for slice outputs) ---
add_subdirectory(copy/src)

# add_audio_plugin(<Name> SOURCES ... [TESTS test.cpp ...])      everything lands in out/<Name>/:
#   vst3/<Name>.vst3/Contents/<arch>/<Name>.(vst3|so)   the VST3 bundle
#   vst2/<Name>.(dll|so)                                VST2 (ZVELTA_BUILD_VST2)
#   tests/<Name>_test                                   the plugin's own tests
#   tests/<Name>_check                                  the checks every plugin has to pass (tools/testkit/checks.h),
#                                                       tuned by tests/common_checks.cpp if that file exists
#   tests/<Name>_guicheck                               the editor without a host (tools/guicheck; Linux: needs XTest)
# The test programs link the plugin core directly and need no host. Demo renders go to out/<Name>/demos/.

set(ZVELTA_OUT ${PROJECT_BINARY_DIR}/out)
set_property(GLOBAL PROPERTY ZVELTA_PLUGINS "")

# a fixed output folder, also with the multi-config generators (no Release/ subfolder)
function(zvelta_output target dir name suffix)
  set_target_properties(${target} PROPERTIES OUTPUT_NAME ${name} PREFIX "" ARCHIVE_OUTPUT_NAME ${target}
    RUNTIME_OUTPUT_DIRECTORY $<1:${dir}> LIBRARY_OUTPUT_DIRECTORY $<1:${dir}> ARCHIVE_OUTPUT_DIRECTORY $<1:${PROJECT_BINARY_DIR}/lib>)
  if(suffix)
    set_target_properties(${target} PROPERTIES SUFFIX ${suffix})
  endif()
endfunction()

# the plugin file itself: exports the entry points and nothing else
function(zvelta_module target)
  if(NOT WIN32)
    target_link_options(${target} PRIVATE -Wl,--version-script=${PROJECT_SOURCE_DIR}/cmake/exports.map)
    set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS ${PROJECT_SOURCE_DIR}/cmake/exports.map)
    # "dist" takes the file from the build tree: no folder of this computer in it (packaging/package.py checks that)
    set_target_properties(${target} PROPERTIES SKIP_BUILD_RPATH ON)
  endif()
endfunction()

function(add_audio_plugin NAME)
  cmake_parse_arguments(P "" "" "SOURCES;TESTS" ${ARGN})
  set_property(GLOBAL APPEND PROPERTY ZVELTA_PLUGINS ${NAME})
  set_property(GLOBAL PROPERTY ZVELTA_DIR_${NAME} ${CMAKE_CURRENT_SOURCE_DIR})

  add_library(${NAME}_impl OBJECT ${P_SOURCES})
  target_link_libraries(${NAME}_impl PUBLIC plugin_common PRIVATE zvelta_warnings)
  target_include_directories(${NAME}_impl PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

  add_library(${NAME}_vst3 MODULE ${PROJECT_SOURCE_DIR}/common/vst3/vst3_entry.cpp)
  target_include_directories(${NAME}_vst3 SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party)
  target_link_libraries(${NAME}_vst3 PRIVATE ${NAME}_impl plugin_common zvelta_warnings)
  zvelta_output(${NAME}_vst3 ${ZVELTA_OUT}/${NAME}/vst3/${NAME}.vst3/Contents/${ZVELTA_VST3_ARCH} ${NAME} ${ZVELTA_VST3_SUFFIX})
  zvelta_module(${NAME}_vst3)

  if(ZVELTA_BUILD_VST2)
    add_library(${NAME}_vst2 MODULE ${PROJECT_SOURCE_DIR}/common/vst2/vst2_entry.cpp)
    target_link_libraries(${NAME}_vst2 PRIVATE ${NAME}_impl plugin_common zvelta_warnings)
    zvelta_output(${NAME}_vst2 ${ZVELTA_OUT}/${NAME}/vst2 ${NAME} ${ZVELTA_VST2_SUFFIX})
    zvelta_module(${NAME}_vst2)
  endif()

  if(ZVELTA_BUILD_TESTS)
    if(P_TESTS)
      add_executable(${NAME}_test ${P_TESTS})
      target_link_libraries(${NAME}_test PRIVATE ${NAME}_impl testkit zvelta_warnings)
      zvelta_output(${NAME}_test ${ZVELTA_OUT}/${NAME}/tests ${NAME}_test "")
    endif()
    add_executable(${NAME}_check ${PROJECT_SOURCE_DIR}/tools/testkit/common_main.cpp)
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/common_checks.cpp)
      target_sources(${NAME}_check PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests/common_checks.cpp)
      target_compile_definitions(${NAME}_check PRIVATE TK_HAS_CONFIG)
    endif()
    target_link_libraries(${NAME}_check PRIVATE ${NAME}_impl testkit zvelta_warnings)
    zvelta_output(${NAME}_check ${ZVELTA_OUT}/${NAME}/tests ${NAME}_check "")
    # the editor: undo, A/B, preset browser, scales ... ("window", "bench", "shots <dir>": see guicheck.cpp)
    if(EXISTS ${PROJECT_SOURCE_DIR}/tools/guicheck/guicheck.cpp AND (WIN32 OR X11_XTest_FOUND))
      add_executable(${NAME}_guicheck ${PROJECT_SOURCE_DIR}/tools/guicheck/guicheck.cpp)
      target_link_libraries(${NAME}_guicheck PRIVATE ${NAME}_impl plugin_common zvelta_warnings $<$<NOT:$<BOOL:${WIN32}>>:X11::Xtst>)
      zvelta_output(${NAME}_guicheck ${ZVELTA_OUT}/${NAME}/tests ${NAME}_guicheck "")
    endif()
  endif()
endfunction()

# target "dist": what a user needs, nothing else
#   build/dist/VST3/<Name>.vst3   build/dist/VST2/<Name>.(dll|so)   build/dist/plugins.json (names, versions, categories)
function(zvelta_add_dist_target)
  get_property(names GLOBAL PROPERTY ZVELTA_PLUGINS)
  set(deps "")
  set(lines "")
  foreach(name IN LISTS names)
    get_property(dir GLOBAL PROPERTY ZVELTA_DIR_${name})
    list(APPEND deps ${name}_vst3)
    if(TARGET ${name}_vst2)
      list(APPEND deps ${name}_vst2)
    endif()
    string(APPEND lines "${name}|${dir}\n")
  endforeach()
  file(WRITE ${PROJECT_BINARY_DIR}/dist-plugins.txt "${lines}")
  add_custom_target(dist
    COMMAND ${CMAKE_COMMAND} -DOUT=${ZVELTA_OUT} -DDIST=${PROJECT_BINARY_DIR}/dist -DLIST=${PROJECT_BINARY_DIR}/dist-plugins.txt
      -DVST2_SUFFIX=${ZVELTA_VST2_SUFFIX} -DWITH_VST2=${ZVELTA_BUILD_VST2} -DPLATFORM=${ZVELTA_VST3_ARCH} -DSUITE_VERSION=${PROJECT_VERSION}
      -P ${PROJECT_SOURCE_DIR}/cmake/ZveltaDist.cmake
    DEPENDS ${deps}
    COMMENT "Collecting the plugins in ${PROJECT_BINARY_DIR}/dist"
    VERBATIM)
endfunction()

# The test library, the command-line host checks and the CTest entries.
add_library(testkit STATIC
  tools/testkit/testkit.cpp tools/testkit/sections.cpp tools/testkit/checks.cpp)
# (an object file, not part of the library: it replaces operator new and must always be linked in)
add_library(testkit_alloc OBJECT tools/testkit/alloc_hook.cpp)
target_include_directories(testkit PUBLIC tools/testkit)
target_include_directories(testkit_alloc PRIVATE tools/testkit)
target_link_libraries(testkit_alloc PRIVATE plugin_common)
target_link_libraries(testkit PUBLIC plugin_common PRIVATE zvelta_warnings INTERFACE $<TARGET_OBJECTS:testkit_alloc>)

# the test kit's own test: does every check catch the fault it is there for? -> out/Testkit/tests/Testkit_test
if(NOT ONLY_PLUGINS)
  add_executable(Testkit_test tools/testkit/selftest.cpp)
  target_link_libraries(Testkit_test PRIVATE testkit zvelta_warnings)
  zvelta_output(Testkit_test ${ZVELTA_OUT}/Testkit/tests Testkit_test "")
endif()

# VST2 host check: loads a built plugin the way a DAW does -> out/tools/vst2check
file(STRINGS ${PROJECT_SOURCE_DIR}/tools/vst2check/vst2check.cpp portable REGEX "dlopen")
if(ZVELTA_BUILD_VST2 AND (WIN32 OR portable))
  add_executable(vst2check tools/vst2check/vst2check.cpp)
  target_link_libraries(vst2check PRIVATE zvelta_flags zvelta_warnings ${ZVELTA_GUI_LIBS})
  zvelta_output(vst2check ${ZVELTA_OUT}/tools vst2check "")
endif()

# VST3 host check: threads, automation, odd buffers, bypass, windows ... -> out/tools/vst3check
if(EXISTS ${PROJECT_SOURCE_DIR}/tools/vst3check/vst3check.cpp)
  add_executable(vst3check tools/vst3check/vst3check.cpp)
  target_include_directories(vst3check SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party)
  target_link_libraries(vst3check PRIVATE zvelta_flags zvelta_warnings ${ZVELTA_GUI_LIBS})
  zvelta_output(vst3check ${ZVELTA_OUT}/tools vst3check "")
endif()

# tests of the DSP and synthesizer building blocks in common/dsp and common/synth -> out/SynthLib/tests/SynthLib_test
if(NOT ONLY_PLUGINS AND NOT MSVC)   # (uses __attribute__((format)))
  find_package(Threads REQUIRED)
  add_executable(SynthLib_test tools/synthlib_test/synthlib_test.cpp)
  target_include_directories(SynthLib_test PRIVATE common)
  target_link_libraries(SynthLib_test PRIVATE zvelta_flags zvelta_warnings Threads::Threads)
  zvelta_output(SynthLib_test ${ZVELTA_OUT}/SynthLib/tests SynthLib_test "")
endif()

# out/tests-<config>.txt: every test program that must exist, so that test.py notices a missing one
function(zvelta_finish_tests)
  get_property(names GLOBAL PROPERTY ZVELTA_PLUGINS)
  set(list "")
  foreach(name IN LISTS names)
    foreach(kind test check guicheck)
      if(TARGET ${name}_${kind})
        string(APPEND list "${name}/tests/$<TARGET_FILE_NAME:${name}_${kind}>\n")
      endif()
    endforeach()
  endforeach()
  foreach(extra Testkit SynthLib)
    if(TARGET ${extra}_test)
      string(APPEND list "${extra}/tests/$<TARGET_FILE_NAME:${extra}_test>\n")
    endif()
  endforeach()
  file(GENERATE OUTPUT ${ZVELTA_OUT}/tests-$<CONFIG>.txt CONTENT "${list}")

  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_Interpreter_FOUND)
    # one CTest test: test.py spreads the parts of all plugins over the cores by itself
    add_test(NAME suite COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/test.py --build-dir ${PROJECT_BINARY_DIR})
    set_tests_properties(suite PROPERTIES RUN_SERIAL ON TIMEOUT 3600)
  else()
    message(STATUS "Python 3 not found: scripts/test.py and ctest are not available")
  endif()
endfunction()

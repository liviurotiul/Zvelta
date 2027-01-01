add_audio_plugin(Crater
  SOURCES crater.cpp crater_editor.cpp crater_engine.cpp crater_render.cpp crater_dsp.cpp crater_chains.cpp
    crater_bombs.cpp crater_impacts.cpp crater_risers.cpp crater_swells.cpp crater_techno.cpp
  TESTS tests/crater_test.cpp tests/crater_test_kit.cpp tests/crater_sounds_test.cpp tests/crater_techno_test.cpp tests/crater_gui_test.cpp tests/crater_x11_test.cpp)

if(ZVELTA_BUILD_TESTS)
  if(NOT MSVC AND NOT ZVELTA_SANITIZE)
    # section "stress" overwrites freed memory (a sanitizer build finds a use after free by itself)
    target_compile_definitions(Crater_test PRIVATE CRATER_WRAP_FREE)
    target_link_options(Crater_test PRIVATE -Wl,--wrap=free)
  endif()
  # the sound author's tool: renders single sounds to WAV and times them
  add_executable(Crater_lab tests/crater_lab.cpp)
  target_link_libraries(Crater_lab PRIVATE Crater_impl plugin_common zvelta_warnings)
  zvelta_output(Crater_lab ${ZVELTA_OUT}/Crater/tests Crater_lab "")
endif()

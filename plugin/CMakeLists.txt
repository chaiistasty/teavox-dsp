set(JUCE_ROOT "" CACHE PATH "Local JUCE 9.0.4 checkout")
if(NOT EXISTS "${JUCE_ROOT}/CMakeLists.txt")
  message(FATAL_ERROR "Pass -DJUCE_ROOT=/absolute/path/to/JUCE (tested with 9.0.4)")
endif()
add_subdirectory("${JUCE_ROOT}" "${CMAKE_CURRENT_BINARY_DIR}/JUCE" EXCLUDE_FROM_ALL)
juce_add_binary_data(TeaCRTAssets HEADER_NAME TeaCRTData.h NAMESPACE TeaCRTData
                    SOURCES fonts/space-mono-regular.ttf fonts/space-mono-bold.ttf)
set_target_properties(TeaCRTAssets PROPERTIES POSITION_INDEPENDENT_CODE ON)
set(formats VST3 Standalone)
if(APPLE)
  enable_language(OBJCXX)
  list(APPEND formats AU)
endif()

juce_add_plugin(TeaVOXOpen
  COMPANY_NAME "chaiistasty"
  BUNDLE_ID "io.github.chaiistasty.teavoxopen"
  PLUGIN_MANUFACTURER_CODE Chai
  PLUGIN_CODE Tvop
  FORMATS ${formats}
  PRODUCT_NAME "TeaVOX Open"
  DESCRIPTION "TeaVOX Open vocal processor"
  IS_SYNTH FALSE NEEDS_MIDI_INPUT TRUE NEEDS_MIDI_OUTPUT FALSE
  MICROPHONE_PERMISSION_ENABLED TRUE
  MICROPHONE_PERMISSION_TEXT "Use the selected input for live vocal effects."
  COPY_PLUGIN_AFTER_BUILD FALSE
  VST3_CATEGORIES Fx Dynamics Distortion PitchShift
  AU_MAIN_TYPE kAudioUnitType_MusicEffect)
target_sources(TeaVOXOpen PRIVATE
  PluginProcessor.cpp PluginEditor.cpp TealyPage.cpp Tealy.cpp
  NeuralCleaner.cpp InsertCleaner.cpp VocalCleanerPanel.cpp MidiController.cpp)
target_include_directories(TeaVOXOpen PRIVATE . ../include/teavox)
target_compile_features(TeaVOXOpen PUBLIC cxx_std_17)
target_compile_definitions(TeaVOXOpen PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
  JUCE_VST3_CAN_REPLACE_VST2=0 JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0
  JUCE_PLUGINHOST_VST3=1)
target_link_libraries(TeaVOXOpen PRIVATE TeaVOX::dsp TeaCRTAssets juce::juce_audio_utils juce::juce_dsp
                      PUBLIC juce::juce_recommended_config_flags)
if(APPLE)
  target_sources(TeaVOXOpen PRIVATE TealyCharacter.mm TealyTransport.mm)
  set_source_files_properties(TealyCharacter.mm TealyTransport.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
  target_link_libraries(TeaVOXOpen PRIVATE "-framework SceneKit" "-framework AppKit" "-framework Foundation")
  option(TEAVOX_VOICE "Build the separate Apple on-device speech helper" OFF)
  if(TEAVOX_VOICE)
    add_executable(TealyVoice MACOSX_BUNDLE TealyVoiceHelper.mm)
    set_target_properties(TealyVoice PROPERTIES MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/TealyVoice-Info.plist.in" OBJCXX_STANDARD 17)
    target_include_directories(TealyVoice PRIVATE ../include/teavox)
    target_compile_options(TealyVoice PRIVATE -fobjc-arc)
    target_compile_definitions(TealyVoice PRIVATE TEALY_NEURAL_TTS=0 TEALY_WHISPER=0)
    target_link_libraries(TealyVoice PRIVATE "-framework Foundation" "-framework AppKit" "-framework AVFoundation" "-framework Speech")
    add_dependencies(TeaVOXOpen TealyVoice)
    foreach(fmt IN LISTS formats)
      add_custom_command(TARGET TeaVOXOpen_${fmt} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory "$<TARGET_BUNDLE_DIR:TealyVoice>"
                "$<TARGET_BUNDLE_CONTENT_DIR:TeaVOXOpen_${fmt}>/Resources/TealyVoice.app" VERBATIM)
    endforeach()
  endif()
else()
  find_package(CURL 7.85 REQUIRED)
  target_sources(TeaVOXOpen PRIVATE TealyTransport.cpp SuiteFallback.cpp)
  target_link_libraries(TeaVOXOpen PRIVATE CURL::libcurl)
endif()
if(TEAVOX_TESTS)
  foreach(name IN ITEMS Tealy TealyVoice MidiController Plugin PresetSelection)
    add_executable(open_test_${name})
    target_sources(open_test_${name} PRIVATE tests/${name}Tests.cpp)
    target_include_directories(open_test_${name} PRIVATE . ../include/teavox "${JUCE_ROOT}/modules")
    target_link_libraries(open_test_${name} PRIVATE TeaVOXOpen)
    target_compile_definitions(open_test_${name} PRIVATE JUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1)
    if(APPLE)
      target_link_options(open_test_${name} PRIVATE "-Wl,-exported_symbol,_main")
    endif()
    add_test(NAME Open${name} COMMAND open_test_${name})
  endforeach()
endif()

cmake_minimum_required(VERSION 3.22)
project(VocalVazz VERSION 0.1.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
include(FetchContent)
FetchContent_Declare(juce GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.4)
FetchContent_MakeAvailable(juce)
juce_add_plugin(VocalVazz PRODUCT_NAME "VOCAL VAZZ" COMPANY_NAME "VAZZ"
  PLUGIN_MANUFACTURER_CODE Vazz PLUGIN_CODE Vocl FORMATS VST3 NEEDS_MIDI_INPUT FALSE)
target_sources(VocalVazz PRIVATE Source/Plugin.cpp)
target_compile_definitions(VocalVazz PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(VocalVazz PRIVATE juce::juce_audio_utils juce::juce_dsp
  PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)

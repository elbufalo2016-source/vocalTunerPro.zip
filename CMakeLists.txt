cmake_minimum_required(VERSION 3.22)
project(VocalTunerPro VERSION 1.0.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
include(FetchContent)
FetchContent_Declare(juce GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.4 GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(juce)
juce_add_plugin(VocalTunerPro PRODUCT_NAME "Vocal Tuner Pro" COMPANY_NAME "VocalTuner"
  PLUGIN_MANUFACTURER_CODE Vtun PLUGIN_CODE Vtpr FORMATS VST3 Standalone
  MICROPHONE_PERMISSION_ENABLED TRUE)
juce_add_binary_data(Assets SOURCES Assets/ui.png)
target_sources(VocalTunerPro PRIVATE Source/Plugin.cpp)
target_compile_definitions(VocalTunerPro PUBLIC JUCE_VST3_CAN_REPLACE_VST2=0 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(VocalTunerPro PRIVATE Assets juce::juce_audio_utils PUBLIC juce::juce_recommended_config_flags)

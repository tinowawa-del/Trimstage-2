cmake_minimum_required(VERSION 3.22)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
project(TrimStage VERSION 1.0.0)
set(CMAKE_CXX_STANDARD 17)
include(FetchContent)
FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.4 GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)
juce_add_plugin(TrimStage FORMATS VST3 Standalone PRODUCT_NAME "ONIT TRIMSTAGE"
    COMPANY_NAME "ONIT" PLUGIN_MANUFACTURER_CODE Homm PLUGIN_CODE Trs1
    VST3_CATEGORIES Fx Dynamics)
target_sources(TrimStage PRIVATE Source/Plugin.cpp)
target_compile_definitions(TrimStage PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(TrimStage PRIVATE juce::juce_audio_utils PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)

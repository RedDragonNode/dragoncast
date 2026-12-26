cmake_minimum_required(VERSION 3.28...3.30)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/bootstrap.cmake" NO_POLICY_SCOPE)

project(${_name} VERSION ${_version})

option(ENABLE_FRONTEND_API "Use obs-frontend-api for UI functionality" ON)
option(ENABLE_QT "Use Qt functionality" ON)

include(compilerconfig)
include(defaults)
include(helpers)

add_library(${CMAKE_PROJECT_NAME} MODULE)

find_package(libobs REQUIRED)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::libobs)

if(ENABLE_FRONTEND_API)
  find_package(obs-frontend-api REQUIRED)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::obs-frontend-api)
endif()

if(ENABLE_QT)
  find_package(Qt6 COMPONENTS Widgets Core)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE Qt6::Core Qt6::Widgets)
  target_compile_options(
    ${CMAKE_PROJECT_NAME}
    PRIVATE $<$<C_COMPILER_ID:Clang,AppleClang>:-Wno-quoted-include-in-framework-header -Wno-comma>
  )
  set_target_properties(
    ${CMAKE_PROJECT_NAME}
    PROPERTIES AUTOMOC ON AUTOUIC ON AUTORCC ON
  )
endif()

target_sources(
  ${CMAKE_PROJECT_NAME}
  PRIVATE
    src/plugin-main.cpp
    src/net-http.cpp
    src/net-http.hpp
    src/net-websocket.cpp
    src/net-websocket.hpp
    src/accounts.cpp
    src/accounts.hpp
    src/streamerbot-page.cpp
    src/streamerbot-page.hpp
    src/dragondock-client.cpp
    src/dragondock-client.hpp
    src/plugin-icons.cpp
    src/plugin-icons.hpp
    src/ask.cpp
    src/ask.hpp
    src/canvas-projector.cpp
    src/canvas-projector.hpp
    src/obs-stream.cpp
    src/obs-stream.hpp
    src/streamerbot.cpp
    src/streamerbot.hpp
    src/profile-bar.cpp
    src/profile-bar.hpp
    src/sleepychat-page.cpp
    src/sleepychat-page.hpp
    src/chat-source.cpp
    src/chat-source.hpp
    src/chat-hub.cpp
    src/chat-hub.hpp
    src/chat-docks.cpp
    src/chat-docks.hpp
    src/stream-info-editor.cpp
    src/stream-info-editor.hpp
    src/emoji-picker.cpp
    src/emoji-picker.hpp
    src/third_party/browser-panel.hpp
    src/audio-tap.cpp
    src/audio-tap.hpp
    src/stream-target.cpp
    src/stream-target.hpp
    src/target-dialog.cpp
    src/target-dialog.hpp
    src/properties-view.cpp
    src/canvas-manager.cpp
    src/canvas-manager.hpp
    src/canvas-dock.cpp
    src/canvas-dock.hpp
    src/canvas-dialog.cpp
    src/canvas-dialog.hpp
    src/source-search.cpp
    src/source-search.hpp
    src/properties-view.hpp
    src/multistream-dock.cpp
    src/multistream-dock.hpp
    src/settings-dialog.cpp
    src/settings-dialog.hpp
    src/scene-tree.cpp
    src/scene-tree.hpp
    src/obs-style.cpp
    src/obs-style.hpp
    src/new-scene-dialog.cpp
    src/new-scene-dialog.hpp
)

find_package(CURL REQUIRED)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE CURL::libcurl)
find_package(Qt6 COMPONENTS Network REQUIRED)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE Qt6::Network)
if(WIN32)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE crypt32 ws2_32)
endif()

set_target_properties_plugin(${CMAKE_PROJECT_NAME} PROPERTIES OUTPUT_NAME ${_name})

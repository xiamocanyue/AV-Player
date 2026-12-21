cmake_minimum_required(VERSION 3.16)
project(MiniPlayer LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)

set(VIDEO_PLAY_QT_DIR "D:/QT6/6.12.0/msvc2022_64" CACHE PATH "Local Qt installation")
set(CMAKE_PREFIX_PATH
    "${VIDEO_PLAY_QT_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/build/generators"
)

find_package(Qt6 REQUIRED COMPONENTS Widgets OpenGLWidgets Multimedia Pdf)
find_package(ffmpeg CONFIG REQUIRED)
find_package(stb CONFIG REQUIRED)
find_package(glm CONFIG REQUIRED)

add_executable(MiniPlayer
    qt/Main.cpp
    qt/MainWindow.cpp
    qt/Media/MediaController.cpp
    qt/Media/MediaItem.cpp
    qt/Media/MediaPlaylist.cpp
    qt/UI/ControllerWidget.cpp
    qt/UI/PlayerWidget.cpp
    qt/UI/PlaylistWidget.cpp
    AVPlayer/qt/OpenGLView.cpp
    AVPlayer/src/Core/SyncNotify.cpp
    AVPlayer/src/Core/TaskPool.cpp
    AVPlayer/src/Engine/AVSynchronizer.cpp
    AVPlayer/src/Engine/AudioPipelineImpl.cpp
    AVPlayer/src/Engine/AudioSpeakerImpl.cpp
    AVPlayer/src/Engine/GLContext.cpp
    AVPlayer/src/Engine/PlayerImpl.cpp
    AVPlayer/src/Engine/VideoDisplayImpl.cpp
    AVPlayer/src/Engine/VideoPipelineImpl.cpp
    AVPlayer/src/Reader/AudioDecoder.cpp
    AVPlayer/src/Reader/DemuxerImpl.cpp
    AVPlayer/src/Reader/FileReader.cpp
    AVPlayer/src/Reader/VideoDecoder.cpp
    AVPlayer/src/Utils/CudaFrameRender.cpp
    AVPlayer/src/Utils/GLTexturePool.cpp
    AVPlayer/src/Utils/GLUtils.cpp
    AVPlayer/src/VideoFilter/FaceStickerFilter.cpp
    AVPlayer/src/VideoFilter/FilpVerticalFilter.cpp
    AVPlayer/src/VideoFilter/GrayFilter.cpp
    AVPlayer/src/VideoFilter/InvertFilter.cpp
    AVPlayer/src/VideoFilter/VideoFilterImpl.cpp
    AVPlayer/src/VideoFilter/BrightnessFilter.cpp
    AVPlayer/src/Writer/AudioEncoder.cpp
    AVPlayer/src/Writer/FileWriter.cpp
    AVPlayer/src/Writer/MuxerImpl.cpp
    AVPlayer/src/Writer/VideoEncoder.cpp
    3rdparty/glad/src/glad.c
)

target_include_directories(MiniPlayer PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/qt"
    "${CMAKE_CURRENT_SOURCE_DIR}/qt/UI"
    "${CMAKE_CURRENT_SOURCE_DIR}/AVPlayer/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/AVPlayer/qt"
    "${CMAKE_CURRENT_SOURCE_DIR}/AVPlayer/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/glad/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/InspireFace-x86_64/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/InspireFace-arm64/include"
)

target_compile_definitions(MiniPlayer PRIVATE
    RESOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/resource"
)

target_link_libraries(MiniPlayer PRIVATE
    Qt6::Widgets
    Qt6::OpenGLWidgets
    Qt6::Multimedia
    Qt6::Pdf
    ffmpeg::ffmpeg
    stb::stb
    glm::glm
    "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/InspireFace-x86_64/lib/InspireFace.lib"
)

add_custom_command(TARGET MiniPlayer POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/InspireFace-x86_64/lib/libInspireFace.dll"
        "$<TARGET_FILE_DIR:MiniPlayer>/libInspireFace.dll"
)

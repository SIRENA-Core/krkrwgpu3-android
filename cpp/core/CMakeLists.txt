set(KRKRWGPU3_CORE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cpp/core)

set(KRKRWGPU3_CORE_SRC
    ${KRKRWGPU3_CORE_PATH}/archive/CxdecBootstrap.cpp
    ${KRKRWGPU3_CORE_PATH}/archive/CxdecRuntime.cpp
    ${KRKRWGPU3_CORE_PATH}/archive/TextStream.cpp
    ${KRKRWGPU3_CORE_PATH}/archive/TVPArchive.cpp
    ${KRKRWGPU3_CORE_PATH}/archive/TVPStorage.cpp
    ${KRKRWGPU3_CORE_PATH}/archive/UtilStreams.cpp
    ${KRKRWGPU3_CORE_PATH}/archive/XP3Archive.cpp
    ${KRKRWGPU3_CORE_PATH}/archive/encoding/gbk2unicode.c
    ${KRKRWGPU3_CORE_PATH}/archive/encoding/jis2unicode.c
    ${KRKRWGPU3_CORE_PATH}/main/NativeEventQueue.cpp
    ${KRKRWGPU3_CORE_PATH}/main/SystemControl.cpp
    ${KRKRWGPU3_CORE_PATH}/main/TVPApplication.cpp
    ${KRKRWGPU3_CORE_PATH}/main/TVPEvent.cpp
    ${KRKRWGPU3_CORE_PATH}/main/TVPSystem.cpp
    ${KRKRWGPU3_CORE_PATH}/main/WindowIntf.cpp
    ${KRKRWGPU3_CORE_PATH}/media/font/CharacterData.cpp
    ${KRKRWGPU3_CORE_PATH}/media/font/FreeTypeFontRasterizer.cpp
    ${KRKRWGPU3_CORE_PATH}/media/font/FreeTypeImp.cpp
    ${KRKRWGPU3_CORE_PATH}/media/font/PrerenderedFont.cpp
    ${KRKRWGPU3_CORE_PATH}/media/font/TVPFont.cpp
    ${KRKRWGPU3_CORE_PATH}/media/image/BitmapInfomation.cpp
    ${KRKRWGPU3_CORE_PATH}/media/image/GraphicsLoadThread.cpp
    ${KRKRWGPU3_CORE_PATH}/media/image/LoadBMP.cpp
    ${KRKRWGPU3_CORE_PATH}/media/image/LoadTLG.cpp
    ${KRKRWGPU3_CORE_PATH}/media/image/SaveTLG5.cpp
    ${KRKRWGPU3_CORE_PATH}/media/image/SaveTLG6.cpp
    ${KRKRWGPU3_CORE_PATH}/media/image/TVPGraphicsLoader.cpp
    ${KRKRWGPU3_CORE_PATH}/media/movie/krmovie.cpp
    ${KRKRWGPU3_CORE_PATH}/media/sound/RIFFWaveDecoder.cpp
    ${KRKRWGPU3_CORE_PATH}/media/sound/TVPWaveManager.cpp
    ${KRKRWGPU3_CORE_PATH}/media/sound/WaveDecodeThread.cpp
    ${KRKRWGPU3_CORE_PATH}/media/sound/WaveLoopManager.cpp
    ${KRKRWGPU3_CORE_PATH}/media/sound/WaveSegmentQueue.cpp
    ${KRKRWGPU3_CORE_PATH}/msg/TVPDebug.cpp
    ${KRKRWGPU3_CORE_PATH}/msg/TVPMsg.cpp
    ${KRKRWGPU3_CORE_PATH}/render/gl/blend_function.cpp
	${KRKRWGPU3_CORE_PATH}/render/gl/tvpgl.cpp
	${KRKRWGPU3_CORE_PATH}/render/ComplexRect.cpp
    ${KRKRWGPU3_CORE_PATH}/render/DrawDevice.cpp
    ${KRKRWGPU3_CORE_PATH}/render/LayerAccessibility.cpp
    ${KRKRWGPU3_CORE_PATH}/render/LayerBitmap.cpp
    ${KRKRWGPU3_CORE_PATH}/render/LayerManager.cpp
    ${KRKRWGPU3_CORE_PATH}/render/LayerTreeOwner.cpp
    ${KRKRWGPU3_CORE_PATH}/render/MainWindowLayer.cpp
    ${KRKRWGPU3_CORE_PATH}/render/RenderManager.cpp
    ${KRKRWGPU3_CORE_PATH}/render/TransIntf.cpp
	${KRKRWGPU3_CORE_PATH}/render/TVPColor.cpp
    ${KRKRWGPU3_CORE_PATH}/render/TVPCompositor.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativeAsyncTrigger.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativeBasicDrawDevice.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativeNullDrawDevice.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativeBitmap.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativeBitmapLayerTreeOwner.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativeCDDASoundBuffer.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativeClipboard.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativeDebug.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativeFont.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativeImageFunction.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativeKAGParser.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativeLayer.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativeMenuItem.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativeMIDISoundBuffer.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativePad.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativePhaseVocoder.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativePlugins.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativeRect.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativeScript.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativeStorages.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativeSystem.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativeTimer.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativeVideoOverlay.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativeWaveSoundBuffer.cpp
    ${KRKRWGPU3_CORE_PATH}/script/tjsNativeWindow.cpp
    ${KRKRWGPU3_CORE_PATH}/script/TVPScript.cpp
    ${KRKRWGPU3_CORE_PATH}/utils/PhaseVocoderDSP.cpp
    ${KRKRWGPU3_CORE_PATH}/utils/Random.cpp
    ${KRKRWGPU3_CORE_PATH}/utils/RealFFT.cpp
	${KRKRWGPU3_CORE_PATH}/utils/ResampleImage.cpp
    ${KRKRWGPU3_CORE_PATH}/utils/TVPSettings.cpp
    ${KRKRWGPU3_CORE_PATH}/utils/TVPTimer.cpp
    ${KRKRWGPU3_CORE_PATH}/utils/VelocityTracker.cpp
    ${KRKRWGPU3_CORE_PATH}/utils/WaveFormatConverter.cpp
	${KRKRWGPU3_CORE_PATH}/utils/WeightFunctor.cpp
	${KRKRWGPU3_CORE_PATH}/utils/math/md5.c
)

set(KRKRWGPU3_CORE_FFMPEG_SRC
    ${KRKRWGPU3_CORE_PATH}/media/movie/CodecAudioFFmpeg.cpp
    ${KRKRWGPU3_CORE_PATH}/media/movie/CodecDemuxFFmpeg.cpp
    ${KRKRWGPU3_CORE_PATH}/media/movie/CodecVideoFFmpeg.cpp
    ${KRKRWGPU3_CORE_PATH}/media/movie/InputStream.cpp
    ${KRKRWGPU3_CORE_PATH}/media/movie/krffmpeg.cpp
    ${KRKRWGPU3_CORE_PATH}/media/movie/KRMovieLayer.cpp
	${KRKRWGPU3_CORE_PATH}/media/movie/KRMovieOverlay.cpp
    ${KRKRWGPU3_CORE_PATH}/media/movie/KRStreamInfo.cpp
    ${KRKRWGPU3_CORE_PATH}/media/movie/Message.cpp
    ${KRKRWGPU3_CORE_PATH}/media/movie/MessageQueue.cpp
    ${KRKRWGPU3_CORE_PATH}/media/movie/VideoPlayer.cpp
    ${KRKRWGPU3_CORE_PATH}/media/movie/VideoPlayerAudio.cpp
    ${KRKRWGPU3_CORE_PATH}/media/movie/VideoPlayerVideo.cpp
    ${KRKRWGPU3_CORE_PATH}/media/movie/VideoReferenceClock.cpp
)

if(KR_ENABLE_VULKAN)
    set(kr_vk_dir "${KRKRWGPU3_CORE_PATH}/render/vulkan")
    file(GLOB kr_glslc "${CMAKE_ANDROID_NDK}/shader-tools/*/glslc"
                       "${CMAKE_ANDROID_NDK}/shader-tools/*/glslc.exe")
    list(GET kr_glslc 0 kr_glslc)
    add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/sharpen.inc"
        COMMAND "${kr_glslc}" -O -mfmt=c "${kr_vk_dir}/sharpen.frag"
                -o "${CMAKE_CURRENT_BINARY_DIR}/sharpen.inc"
        DEPENDS "${kr_vk_dir}/sharpen.frag" VERBATIM)
    list(APPEND KRKRWGPU3_CORE_SRC "${kr_vk_dir}/Presenter.cpp"
                                 "${CMAKE_CURRENT_BINARY_DIR}/sharpen.inc")
    set_source_files_properties("${kr_vk_dir}/Presenter.cpp"
        PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
    set_source_files_properties("${KRKRWGPU3_CORE_PATH}/render/TVPCompositor.cpp"
        "${KRKRWGPU3_CORE_PATH}/utils/TVPSettings.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/cpp/environ/sdl3/sdl3_entry.cpp"
        PROPERTIES COMPILE_DEFINITIONS KR_ENABLE_VULKAN=1)
endif()

if(KR_WGPU_ACTIVE)
    list(APPEND KRKRWGPU3_CORE_SRC "${KRKRWGPU3_CORE_PATH}/render/wgpu/Output.cpp")
    set(krwg_sources "${KRKRWGPU3_CORE_PATH}/render/wgpu/Output.cpp"
        "${KRKRWGPU3_CORE_PATH}/render/TVPCompositor.cpp"
        "${KRKRWGPU3_CORE_PATH}/render/RenderManager.cpp"
        "${KRKRWGPU3_CORE_PATH}/utils/TVPSettings.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/cpp/environ/sdl3/sdl3_entry.cpp")
    set_property(SOURCE ${krwg_sources} APPEND PROPERTY COMPILE_DEFINITIONS KR_ENABLE_WGPU=1)
    if(KR_WGPU_GPU_MESH)
        set_property(SOURCE ${krwg_sources} APPEND PROPERTY COMPILE_DEFINITIONS KR_WGPU_GPU_MESH=1)
    endif()
    set_property(SOURCE ${krwg_sources} APPEND PROPERTY INCLUDE_DIRECTORIES
        "${CMAKE_CURRENT_SOURCE_DIR}/rust/presenter")
endif()

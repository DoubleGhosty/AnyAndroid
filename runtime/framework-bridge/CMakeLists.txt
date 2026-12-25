add_library(aa_bridge STATIC
  android_app.cpp
  android_res.cpp
  android_webkit.cpp
  android_widget.cpp
  bridge.cpp
  framework_appmem.cpp
  framework_canvas.cpp
  framework_effects.cpp
  framework_egl.cpp
  framework_fonts.cpp
  framework_graphics.cpp
  framework_images.cpp
  image_codecs.cpp
  framework_debug.cpp
  framework_drm.cpp
  framework_input.cpp
  framework_packages.cpp
  framework_sensors.cpp
  framework_interpolator.cpp
  framework_matrix.cpp
  framework_motion_event.cpp
  framework_paint.cpp
  framework_path.cpp
  framework_region.cpp
  framework_surface.cpp
  framework_surface_texture.cpp
  shared_frames.cpp
  host_notifications.cpp
  egl_core.cpp
  gl_host.cpp
  gles_host.cpp
  gles_native.cpp
  framework_native_activity.cpp
  framework_gles.cpp
  framework_text.cpp
  framework_vector_drawable.cpp
  file_player.cpp
  framework_media_player.cpp
  framework_audio_track.cpp
  framework_sound_pool.cpp
  audio_flinger.cpp
  media_decoder.cpp
  framework_media_codec.cpp
  media_codec_mf.cpp
  video_output.cpp
  framework_media_extractor.cpp
  media_extractor.cpp
  media_mp3_extractor.cpp
  media_mp3_decoder.cpp
  mediandk_native.cpp
  opensles_engine.cpp
  opensles_player.cpp
  opensles_track.cpp
  framework_velocity_tracker.cpp
  input_dispatcher.cpp
  input_routing.cpp
  key_character_map.cpp
  motion_event.cpp
  framework_natives.cpp
  framework_parcel.cpp
  framework_resources.cpp
  framework_sqlite.cpp
  framework_sqlite_vfs.cpp
  java_lang.cpp
  java_reflect.cpp
  java_util.cpp
  libcore_charsets.cpp
  libcore_dex.cpp
  libcore_expat.cpp
  libcore_files.cpp
  libcore_icu.cpp
  libcore_lang.cpp
  libcore_math.cpp
  libcore_natives.cpp
  libcore_net.cpp
  libcore_nio.cpp
  libcore_regex.cpp
  libcore_zip.cpp
  native_libraries.cpp
  native_memory.cpp
  process_ipc.cpp
  skia_bridge.cpp
  text_services.cpp)
target_link_libraries(aa_bridge PRIVATE aa_expat aa_miniz aa_regex aa_skia aa_sqlite aa_tremolo aa_mp3dec aa_conscrypt)
if(WIN32)
  target_link_libraries(aa_bridge PRIVATE ws2_32 iphlpapi winmm windowscodecs ole32 shell32 opengl32 gdi32)  # winmm: waveOut (audio_flinger.cpp)  # sockets and interfaces of libcore (libcore_net.cpp)
  # Media Foundation's GUIDs (media_codec_mf.cpp); mfplat.dll itself is loaded at run time.
  target_link_libraries(aa_bridge PRIVATE mfuuid)
endif()
target_link_libraries(aa_bridge PUBLIC aa_dex aa_vfs aa_res aa_text aa_elf aa_bionic aa_webview)
if(AA_ARM64)
  # lib/arm64-v8a by translation (ADR-013).
  target_link_libraries(aa_bridge PRIVATE aa_arm64)
  target_compile_definitions(aa_bridge PRIVATE AA_HAVE_ARM64)
endif()

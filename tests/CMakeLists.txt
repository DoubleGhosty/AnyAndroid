add_subdirectory(native/elf)
add_executable(aa_unit_tests
  unit/test_main.cpp
  unit/test_common.cpp
  unit/test_apk.cpp
  unit/test_runtime.cpp
  unit/test_threads_gc.cpp
  unit/test_video_output.cpp
  unit/test_reflect.cpp
  unit/test_jni.cpp
  unit/test_image.cpp
  unit/test_proc.cpp
  unit/test_input.cpp
  unit/test_motion_event.cpp
  unit/test_libcore.cpp
  unit/test_graphics.cpp
  unit/test_native_memory.cpp
  unit/test_zip.cpp
  unit/test_regex.cpp
  unit/test_resources.cpp
  unit/test_res_compiler.cpp
  unit/test_skia.cpp
  unit/test_text.cpp
  unit/test_media_codec.cpp
  unit/test_media_encoder.cpp
  unit/test_video_input.cpp
  unit/test_media_recorder.cpp
  unit/test_media_video.cpp
  unit/test_gl.cpp
  unit/test_shared_frames.cpp
  unit/test_media_extractor.cpp
  unit/test_media_gapless.cpp
  unit/test_media_fragments.cpp
  unit/test_media_flac.cpp
  unit/test_media_mp3.cpp
  unit/test_media_amr.cpp
  unit/test_media_ogg_wav.cpp
  unit/test_media_opus.cpp
  unit/test_media_mkv.cpp
  unit/test_media_retriever.cpp
  unit/test_media_muxer.cpp
  unit/test_tone_generator.cpp
  unit/test_camera2ndk.cpp
  unit/test_camera_metadata.cpp
  unit/test_camera_pictures.cpp
  unit/test_host_camera.cpp
  unit/test_host_location.cpp
  unit/test_host_sensors.cpp
  unit/test_native_sensors.cpp
  unit/test_host_hello.cpp
  unit/test_host_recognizers.cpp
  unit/test_host_voices.cpp
  unit/test_host_printers.cpp
  unit/test_host_network.cpp
  unit/test_image_animation.cpp
  unit/test_mediandk.cpp
  unit/test_audio_capture.cpp
  unit/test_native_audio.cpp
  unit/test_native_buffers.cpp
  unit/test_native_images.cpp
  unit/test_native_families.cpp
  unit/test_keyboard.cpp
  unit/test_clipboard.cpp
  unit/test_input_method.cpp
  unit/test_elf.cpp
  unit/test_elf_tls.cpp
  unit/test_bionic.cpp)
target_include_directories(aa_unit_tests PRIVATE unit)
target_link_libraries(aa_unit_tests PRIVATE aa_tooling aa_bridge aa_dex aa_apk aa_image aa_vfs aa_regex aa_text aa_skia
                      aa_backend_headless aa_elf aa_bionic)
target_compile_definitions(aa_unit_tests PRIVATE AA_ELF_TEST_DIR="${AA_ELF_TEST_DIR}"
                           AA_MEDIA_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}/e2e/data/media")
add_dependencies(aa_unit_tests aa_elf_test_libs)
if(WIN32)
  target_link_libraries(aa_unit_tests PRIVATE aa_backend_win32)
endif()
if(AA_ARM64)
  target_sources(aa_unit_tests PRIVATE unit/test_arm64.cpp)
  target_link_libraries(aa_unit_tests PRIVATE aa_arm64)
endif()
add_test(NAME unit COMMAND aa_unit_tests)
# No test opens the host's microphone (audio_capture.h) or webcam (host_camera.h), nor reads its position
# (host_location.h), its sensors (host_sensors.h), its voices (host_voices.h) or its recognizers (host_recognizers.h), nor uses
# its printers (host_printers.h) or Windows Hello (host_hello.h); run_check.cmake says the same to the others.
set_tests_properties(unit PROPERTIES ENVIRONMENT "AA_HOST_MICROPHONE=none;AA_HOST_LOCATION=none;AA_HOST_CAMERA=none;AA_HOST_SENSORS=none;AA_HOST_VOICES=none;AA_HOST_PRINTERS=none;AA_HOST_RECOGNIZERS=none;AA_HOST_HELLO=none")
# The same pictures on a processor without AVX2, and by libvpx's C code alone (vpx_ports/x86.h: MMX to SSE4.1, nothing).
foreach(caps 0x3f 0)
  add_test(NAME unit-video-${caps} COMMAND aa_unit_tests media_video)
  set_tests_properties(unit-video-${caps} PROPERTIES ENVIRONMENT "AA_HOST_MICROPHONE=none;AA_HOST_LOCATION=none;AA_HOST_CAMERA=none;AA_HOST_SENSORS=none;AA_HOST_VOICES=none;AA_HOST_PRINTERS=none;AA_HOST_RECOGNIZERS=none;AA_HOST_HELLO=none;VPX_SIMD_CAPS=${caps}")
endforeach()
# Every HandleTable has its own kind tag (framework-bridge/handles.h).
add_test(NAME handle-kinds COMMAND ${CMAKE_COMMAND} -DROOT=${PROJECT_SOURCE_DIR}
  -P ${CMAKE_CURRENT_SOURCE_DIR}/check_handle_kinds.cmake)
add_test(NAME standard-output COMMAND ${CMAKE_COMMAND} -DROOT=${PROJECT_SOURCE_DIR}
  -P ${CMAKE_CURRENT_SOURCE_DIR}/check_standard_output.cmake)

add_executable(aa_fuzz fuzz/fuzz_apk.cpp)
target_link_libraries(aa_fuzz PRIVATE aa_apk aa_dex)
if(MINGW)
  target_link_options(aa_fuzz PRIVATE -municode)
endif()

if(NOT WIN32 OR NOT AA_BUILD_SAMPLES)
  return()
endif()

# --- End-to-end tests on the demo APKs ---------------------------------------
set(S ${AA_SAMPLES_DIR})
set(E ${CMAKE_CURRENT_SOURCE_DIR}/e2e)
# Cross builds run the CLI through their emulator (for example Wine).
set(CLI ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:anyandroid>)

# aa_e2e(<nom> CODE <n> [GOLDEN <fichier> [UNORDERED <regex>]] [MATCH <regex>]
#        [REJECT <regex>]
#        [FRAME <largeur>x<hauteur> [<x>,<y>,#RRGGBB...]] ARGS <arguments...>)
# The `exec --bootclasspath` tests get their own data directory (--data-dir:
# /data and /sdcard of the emulated process), emptied before each run, so that
# they stay independent under `ctest -j` and a failed run leaves nothing behind.
# They share the decompressed APEX modules of the build directory (--apex-cache),
# never the user's; OWN_APEX_CACHE keeps them in the test's data directory instead.
# FRAME: the last frame a window posts is written as a PNG (exec --frame-out),
# which must exist with that size; each probe then gives the colour of a pixel
# of it, read back by `anyandroid image probe`.
function(aa_e2e name)
  # IGNORE <regex>: lines left out of the comparison, which the run may or may not have.
  # DATA_OF <test>: runs on the data directory that test left (kept, not emptied): a second run
  # of the device after a restart. That test must be its fixture (FIXTURES_SETUP, _REQUIRED).
  cmake_parse_arguments(T "OWN_APEX_CACHE" "CODE;GOLDEN;UNORDERED;IGNORE;MATCH;REJECT;ERROR_MATCH;DATA_OF" "FRAME;ARGS" ${ARGN})
  set(args ${T_ARGS})
  set(defs "")
  list(GET args 0 command)
  if(command STREQUAL "exec" AND "--bootclasspath" IN_LIST args)
    if(T_DATA_OF)
      set(data ${CMAKE_CURRENT_BINARY_DIR}/e2e-data/${T_DATA_OF})
      list(APPEND defs -DKEEP_DATA=1)
    else()
      set(data ${CMAKE_CURRENT_BINARY_DIR}/e2e-data/${name})
    endif()
    if(T_OWN_APEX_CACHE)
      set(apex_cache ${data}/apex-cache)
    else()
      set(apex_cache ${PROJECT_BINARY_DIR}/apex-cache)
    endif()
    list(INSERT args 1 --data-dir ${data} --apex-cache ${apex_cache})
    list(APPEND defs -DFRESH_DIR=${data})
  endif()
  if(T_FRAME)
    set(frame ${CMAKE_CURRENT_BINARY_DIR}/e2e-${name}.png)
    list(INSERT args 1 --frame-out ${frame})
    list(POP_FRONT T_FRAME frame_size)
    list(APPEND defs -DFRAME=${frame} -DFRAME_SIZE=${frame_size})
    if(T_FRAME)
      string(REPLACE ";" "|" probes "${T_FRAME}")
      string(REPLACE ";" "|" probe_cli "${CLI}")
      list(APPEND defs -DFRAME_PROBES=${probes} -DPROBE_CLI=${probe_cli})
    endif()
  endif()
  string(REPLACE ";" "|" cmd "${CLI};${args}")
  list(APPEND defs -DCMD=${cmd} -DEXPECT_CODE=${T_CODE} -DACTUAL=${CMAKE_CURRENT_BINARY_DIR}/e2e-${name}.txt)
  if(T_GOLDEN)
    list(APPEND defs -DGOLDEN=${E}/expected/${T_GOLDEN})
  endif()
  if(T_UNORDERED)
    if(T_UNORDERED MATCHES "^\\^")  # run_check.cmake looks for it inside the output, whose start alone ^ finds
      message(FATAL_ERROR "${name} : UNORDERED ne peut pas commencer par ^")
    endif()
    list(APPEND defs "-DUNORDERED=${T_UNORDERED}")
  endif()
  if(T_IGNORE)
    list(APPEND defs "-DIGNORE=${T_IGNORE}")
  endif()
  if(T_MATCH)
    list(APPEND defs "-DMATCH=${T_MATCH}")
  endif()
  if(T_REJECT)
    list(APPEND defs "-DREJECT=${T_REJECT}")
  endif()
  if(T_ERROR_MATCH)
    list(APPEND defs "-DERROR_MATCH=${T_ERROR_MATCH}")
  endif()
  add_test(NAME e2e-${name} COMMAND ${CMAKE_COMMAND} ${defs} -P ${E}/run_check.cmake)
endfunction()

aa_e2e(hello-exec CODE 0 GOLDEN hello-exec.txt
  ARGS exec ${S}/hello-dex.apk com.anyandroid.samples.hello.Hello)
aa_e2e(threads-exec CODE 0 GOLDEN threads-exec.txt
  ARGS exec ${S}/threads-demo.apk com.anyandroid.samples.threads.Main)
aa_e2e(basic-run CODE 0 GOLDEN basic-run.txt
  ARGS run ${S}/basic-activity.apk --yes --headless --script ${E}/basic-activity.script --max-instructions 5000000)
aa_e2e(nav-run CODE 0 GOLDEN nav-run.txt
  ARGS run ${S}/two-screens.apk --yes --headless --script ${E}/two-screens.script --max-instructions 5000000)
# Compiled resources: layout inflated from res/layout, strings of the chosen locale.
aa_e2e(resources-run CODE 0 GOLDEN resources-run.txt
  ARGS run ${S}/resources-demo.apk --yes --headless --locale fr-FR --script ${E}/resources-demo.script --max-instructions 5000000)
aa_e2e(resources-run-default-locale CODE 0 MATCH "Écran « Resources demo »[^\n]*\nLinearLayout vertical\n  TextView \"Hello from compiled resources!\""
  ARGS run ${S}/resources-demo.apk --yes --headless --locale de-DE --do dump --max-instructions 5000000)
aa_e2e(basic-inspect CODE 0 MATCH "Verdict : COMPATIBLE"
  ARGS inspect ${S}/basic-activity.apk)
aa_e2e(basic-inspect-json CODE 0 MATCH "\"verdict\": \"compatible\""
  ARGS inspect ${S}/basic-activity.apk --json)
# G4: native load (dlopen on the bionic shims, initializers run) of the TLS test libraries: one
# with a stack protector and ELF TLS loads; one using the initial-exec model is refused with
# bionic's message for a dlopened library.
# With microG's GmsCore (AA_MICROG_GMS): the NDK's real libc++_shared.so loads (its
# initializers run), and C++ exceptions cross a library linked against it.
if(AA_MICROG_GMS)
  aa_e2e(native-load-libcxx CODE 0 MATCH "libc\\+\\+_shared.so : chargée"
    ARGS native load ${AA_MICROG_GMS} --lib libc++_shared.so)
  # microG's Cronet (Chromium 102): eventfd, epoll, sigaction, ALooper, _ctype_, fnmatch... among its
  # imports; its initializers run.
  aa_e2e(native-load-cronet CODE 0 MATCH "libcronet.102.0.5005.125.so : chargée"
    ARGS native load ${AA_MICROG_GMS} --lib libcronet.102.0.5005.125.so)
  # GmsCore's conscrypt (BoringSSL inside): sockets, mmap, poll, getaddrinfo, threads.
  aa_e2e(native-load-conscrypt CODE 0 MATCH "libconscrypt_gmscore_jni.so : chargée"
    ARGS native load ${AA_MICROG_GMS} --lib libconscrypt_gmscore_jni.so)
  # G5, microG: GmsCore (its own APK, AA_MICROG_GMS) starts on the real framework and shows
  # "microG Settings"; "Google Accounts" opens the account settings, which ask the "account"
  # service (getAccountsAsUser): no account ("None"), "Add Google account". Probes: icons and
  # title strokes of the settings; then the back arrow, the menu, the title, the grey "None",
  # the "+", the divider and the three switches (on, off, on: their thumbs).
  aa_e2e(process-microg-settings CODE 0 MATCH "activité au premier plan"
    FRAME 1080x1920 "50,333,#30323A" "75,520,#5D5F68" "540,645,#DBD9DF" "85,1255,#5D5F68" "60,1440,#5D5F68"
          "74,1605,#5D5F68" "540,1000,#FAF8FE"
    ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
         --input "after-frames 1\nsettle 8000\nquit"
         ${AA_MICROG_GMS} aa.host.ProcessLauncher com.google.android.gms)
  aa_e2e(process-microg-accounts CODE 0 MATCH "service : AccountService.getAccountsAsUser"
    FRAME 1080x1920 "70,82,#5D5F68" "1022,82,#5D5F68" "100,333,#30323A" "238,606,#ADADB3" "73,746,#5D5F68"
          "540,817,#DBD9DF" "970,1126,#F9F8FF" "940,1451,#787A84" "970,1775,#F9F8FF"
    ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
         --trace-services --input "after-frames 1\nsettle 8000\ntap 400 878\nsettle 8000\nquit"
         ${AA_MICROG_GMS} aa.host.ProcessLauncher com.google.android.gms)
  # A switch of microG's preferences toggled ("Allow apps to find accounts", a local setting):
  # SwitchCompat moves the hotspot of its RippleDrawable, which makes HWUI's CanvasProperty
  # objects even with a software canvas (they crashed: nCreateFloat). Probes: the switch's
  # track now in the accent colour (#787A84 before, process-microg-accounts) and its thumb.
  aa_e2e(process-microg-switch CODE 0 MATCH "activité au premier plan"
    FRAME 1080x1920 "940,1451,#4C5E8B" "970,1451,#F9F8FF" "970,1126,#F9F8FF"
    ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
         --input "after-frames 1\nsettle 8000\ntap 400 878\nsettle 8000\ntap 940 1451\nsettle 6000\nquit"
         ${AA_MICROG_GMS} aa.host.ProcessLauncher com.google.android.gms)
  # With the WebView (ADR-010): "Add Google account" opens LoginActivity, which makes its WebView
  # (without one, WebViewFactory refuses: UnsupportedOperationException) and shows its
  # introduction. LoginActivity declares android:process=":ui": it starts in that process
  # (ADR-012 M2c), whose start (microG's Application, the WebView) the wait covers. Probes: the
  # blue header, a stroke of "microG Services", the page, the text,
  # the bottom bar with strokes of CANCEL and SIGN IN.
  if(AA_WEBVIEW2_LOADER)
    aa_e2e(process-microg-login CODE 0 MATCH "cycle : org.microg.gms.auth.login.LoginActivity.onResume"
      FRAME 1080x1920 "540,300,#4285F4" "105,610,#FFFFFF" "540,1200,#FAFAFA" "120,735,#212121" "540,1790,#E4E7E9"
            "104,1850,#1E1E1E" "840,1840,#1F1F1F"
      ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
           --input "after-frames 1\nsettle 8000\ntap 400 878\nsettle 8000\ntap 400 746\nsleep 25000\nsettle 8000\nquit"
           ${AA_MICROG_GMS} aa.host.ProcessLauncher com.google.android.gms)
    set_tests_properties(e2e-process-microg-login PROPERTIES ENVIRONMENT "AA_WEBVIEW2_LOADER=${AA_WEBVIEW2_LOADER}")
  endif()
  aa_e2e(native-cxx-exceptions CODE 0 MATCH "cxx_exceptions\\(\\) = 421"
    ARGS native load ${AA_ELF_TEST_DIR}/libaa_cxxexceptions.so ${AA_GMS_LIBCXX} --call cxx_exceptions)
endif()
# G5, GApps: Google's own GmsCore (PrebuiltGmsCore.apk of a GMS image, AA_GMS_CORE) on that
# image (AA_GMS_SYSTEM_IMAGE, with the GApps' shared libraries and APEX), opened as the "Google"
# entry of the Settings (it has no launcher activity): "Google services" loads its
# recommendations, and without an account shows the "Sign in" card. Probes: the back arrow,
# the menu, the "Recommended" pill and the "All services" one, the card, the G of its logo, the page.
# Google's GmsCore's LevelDB (JNI): file limits (getrlimit) among its imports.
if(AA_GMS_CORE)
  aa_e2e(native-load-leveldb CODE 0 MATCH "libleveldbjni.so : chargée"
    ARGS native load ${AA_GMS_CORE} --lib libleveldbjni.so)
endif()
if(AA_GMS_CORE AND AA_GMS_SYSTEM_IMAGE)
  # Native Cronet in Google's GmsCore: its Chimera module CronetDynamite (libcronet of Chromium 149,
  # loaded in place from the module's APK, "CronetDynamite.apk!/lib/x86_64/...") builds the engine
  # of BaseApplicationContext.getRealCronetEngine (CronetUrlRequestContext, not the Java fallback);
  # CronetProbe's request through CronetEngine.openConnection reaches a server on the loopback
  # (Cronet's network thread on epoll, its init thread on the main Looper through ALooper, an
  # eventfd and a timerfd) and reads the response.
  aa_e2e(process-gmscore-cronet CODE 0 MATCH "cronet : bilan CronetUrlRequestContext 200 bonjour de Cronet"
    ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_GMS_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
         ${AA_GMS_CORE} aa.host.ProcessLauncher com.google.android.gms --probe aa.host.CronetProbe
         --action com.android.settings.action.EXTRA_SETTINGS)
  # Google's security provider in an ordinary application (ProviderInstaller, as Gmail before its
  # first HTTPS connection): GmsCore's code and its Conscrypt library run in the application.
  aa_e2e(process-gms-security-provider CODE 0 MATCH "premier fournisseur : GmsCore_OpenSSL"
    ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_GMS_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
         ${S}/basic-activity.apk aa.host.ProcessLauncher com.anyandroid.samples.basic --probe aa.host.GmsProviderProbe)
  # Google Play services' shared modules in an ordinary application (DynamiteModule, as Google Tasks
  # for its network engine): their provider names a loader in the service's own directory, whose code
  # the application loads; the rest of that directory stays hidden and nothing in it can be changed.
  aa_e2e(process-gms-modules CODE 0
    MATCH "module cronet_dynamite : version [0-9]+, chargeur DynamiteLoader.apk\nchargeur : com.google.android.gms.dynamiteloader.DynamiteLoaderV2\nCronet : com.google.android.gms.chimera.DynamiteModuleInitializer\nécriture refusée true, données privées visibles false"
    ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_GMS_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
         ${S}/basic-activity.apk aa.host.ProcessLauncher com.anyandroid.samples.basic --probe aa.host.GmsModulesProbe)
  # The position by Google Play services (FusedLocationProviderClient, whose binder calls the probe makes): GmsCore asks
  # LocationManager and answers the application with the simulated position, twice in a row (allow-unthrottled-location of
  # the image: not slowed down as an application behind the others); only an approximate one without the precise permission.
  aa_e2e(process-gms-location CODE 0
    MATCH "Google, approchée : état 0, rien\n((processus|application) [^\n]*\n)*position : Google, précise : état 0, fused, à la tour Eiffel à 5 m près, altitude 35.0\n((processus|application) [^\n]*\n)*position : Google, encore : état 0, fused, à la tour Eiffel à 5 m près, altitude 35.0\n((processus|application) [^\n]*\n)*position : Google, de nouveau approchée : état -1, fused, à moins de six kilomètres à 2000 m près"
    ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_GMS_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
         ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.GmsLocationProbe)
  set_tests_properties(e2e-process-gms-location PROPERTIES ENVIRONMENT "AA_HOST_LOCATION=48.8584,2.2945,5,35")
  # On the real network (AA_NETWORK_TESTS, off by default: it needs the Internet and Google's
  # servers): the same native engine asks https://www.google.com/generate_204 four times; HTTPS over
  # TCP and TLS, then, learnt from alt-svc, HTTP/3 over QUIC (UDP, IP_MTU_DISCOVER and IP_RECVTOS
  # set on its socket), as the NetLog of Cronet shows.
  if(AA_NETWORK_TESTS)
    aa_e2e(net-gmscore-cronet-quic CODE 0 MATCH "cronet distant : bilan https quic"
      ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_GMS_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
           ${AA_GMS_CORE} aa.host.ProcessLauncher com.google.android.gms --probe aa.host.CronetRemoteProbe
           --action com.android.settings.action.EXTRA_SETTINGS)
  endif()
  # GmsCore's own signatures as it sees them (GoogleSignatureVerifier checks itself so): v3 with
  # rotation, current signer and history of three certificates (SHA-256 prefixes). Certificates are
  # collected under a lock: a caller asking while a 100 MB APK is verified waits for them.
  # Google's Play Store (Phonesky, extracted beside GmsCore by fetch-android-inputs.sh --gms): its
  # Application is created (the "restrictions" service, HardwareRendererObserver) and its first
  # activity resumed. Its services of android:process=":instant_app_installer" and ":background"
  # run in their own Windows processes (ADR-011), each with its own Application: in the one
  # process of before, the main process's Application did not fit them (ClassCastException).
  get_filename_component(AA_GAPPS_DIR ${AA_GMS_CORE} DIRECTORY)
  if(EXISTS ${AA_GAPPS_DIR}/Phonesky.apk)
    # AssetBrowserActivity, the launcher's, hands over to UnauthenticatedMainActivity (no account)
    # from its onCreate when GmsCore's checks answer at once, its process a child of a
    # system_server of its own (ADR-012 M2e): the screen reached is tested.
    aa_e2e(process-playstore-launch CODE 0 MATCH "cycle : AssetBrowserActivity.onCreate"
      ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_GMS_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
           --input "after-frames 1\nquit"
           ${AA_GAPPS_DIR}/Phonesky.apk aa.host.ProcessLauncher com.android.vending)
    # ADR-011 P5: the Play Store without an account, its four processes (main,
    # :instant_app_installer, :background, :quick_launch) each a Windows process, shows its
    # "Google Play — Sign in" screen (UnauthenticatedMainActivity). Probes: the background, the
    # four colours of the logo, the "Sign in" button on both sides of its text, the menu's dots.
    # CODE ANY: with GmsCore beside it (ADR-012), the Play Store's Dynamite client may restart its
    # process once GmsCore's modules are set up ("Module config changed, forcing restart"), as on
    # a fresh phone; its process is also system_server here, so the run ends with it (a separate
    # system_server comes with activities in child processes, ADR-012 M2). The screen is tested:
    # the script waits for the logo's green, however long the start takes.
    aa_e2e(process-playstore-sign-in CODE ANY MATCH "cycle : com.google.android.finsky.unauthenticated.activity.UnauthenticatedMainActivity.onResume"
      FRAME 1080x1920 "540,300,#FFFFFF" "500,570,#34A853" "600,640,#FBBC04" "500,705,#EA4335" "470,640,#4285F4"
            "420,1342,#0B57D0" "660,1342,#0B57D0" "1035,90,#444746" "540,1700,#FFFFFF"
      ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_GMS_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
           --input "after-frames 1\nwait-pixel 500 570 #34A853 240000\nsettle 3000\nquit"
           ${AA_GAPPS_DIR}/Phonesky.apk aa.host.ProcessLauncher com.android.vending)
    # ADR-012 M2d: "Sign in" on that screen asks GmsCore's com.google authenticator to add an
    # account; the intent it answers starts GmsCore's add-account activities in GmsCore's own
    # processes (another package's activities in that package's processes), up to
    # PreAddAccountActivity, as on a phone. With a system_server of its own (M2e), GmsCore and the
    # Play Store restarting themselves do not end the run. Seen by hand, the flow goes on to
    # Google's sign-in page (MinuteMaidActivity), which depends on Google's servers.
    if(AA_WEBVIEW2_LOADER)
      aa_e2e(process-playstore-add-account CODE 0
        MATCH "cycle : auth.uiflows.addaccount.PreAddAccountActivity.onResume"
        ARGS exec --system-server --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_GMS_SYSTEM_IMAGE}
             --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nwait-pixel 500 570 #34A853 240000\nsleep 30000\nsettle 3000\ntap 540 1342\nsleep 120000\nquit"
             ${AA_GAPPS_DIR}/Phonesky.apk aa.host.ProcessLauncher com.android.vending)
      set_tests_properties(e2e-process-playstore-add-account PROPERTIES ENVIRONMENT "AA_WEBVIEW2_LOADER=${AA_WEBVIEW2_LOADER}")
    endif()
    # ADR-012 M1: the Play Store binds GmsCore's services (Phenotype, clearcut, checkin…): GmsCore,
    # a system application of the GMS image, runs in its own Windows processes beside it, with its
    # own uid and its APK read from the image.
    aa_e2e(process-playstore-gmscore CODE 0
      MATCH "processus attaché : com\\.google\\.android\\.gms \\(un autre processus Windows : true\\)"
      ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_GMS_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
           --input "after-frames 1\nsleep 40000\nquit"
           ${AA_GAPPS_DIR}/Phonesky.apk aa.host.ProcessLauncher com.android.vending)
  endif()
  # The AppSearch schema of GmsCore's People module, set twice as its CPG session manager does
  # (fcxf): getSchema must give back the types hidden from the system, otherwise GmsCore rewrites
  # its request a second time and refuses it (G3AttributionInfo).
  aa_e2e(process-gmscore-people-schema CODE 0
    MATCH "cpg : cachés au système \\[G3AttributionInfo\\]"
    ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_GMS_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
         ${AA_GMS_CORE} aa.host.ProcessLauncher com.google.android.gms --probe aa.host.CpgSchemaProbe
         --action com.android.settings.action.EXTRA_SETTINGS)
  aa_e2e(process-gmscore-signatures CODE 0
    MATCH "GET_SIGNING_CERTIFICATES signataires 1 \\[ 5f2391277b1d[^]]*\\], historique 3 \\[ f0fd6c5b410f"
    ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_GMS_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
         ${AA_GMS_CORE} aa.host.ProcessLauncher com.google.android.gms --probe aa.host.SignaturesProbe
         --action com.android.settings.action.EXTRA_SETTINGS)
  # Cloud Messaging on the real network (AA_NETWORK_TESTS): the boot broadcasts, the device's checkin
  # (android.server.checkin.CHECKIN_NOW, android_id in GSF's Gservices), then GmsCore's GCM service
  # connected to Google's MCS server, as its own "FCM Diagnostics" screen shows. CODE ANY: GmsCore's
  # People module may crash meanwhile (an AppSearch schema check, see STATUS.md), which ends the
  # process with GmsCore's handler; the connection is what is tested.
  if(AA_NETWORK_TESTS)
    aa_e2e(net-gmscore-fcm CODE ANY MATCH "gcm : diagnostic Server: Connected"
      ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_GMS_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
           ${AA_GMS_CORE} aa.host.ProcessLauncher com.google.android.gms --probe aa.host.GcmProbe
           --action com.android.settings.action.EXTRA_SETTINGS)
    # An application asks GmsCore for a Cloud Messaging token (fcm-demo, FcmProbe), for a Firebase
    # project that does not exist: Firebase refuses the key, then Google's registration server, which
    # knows the device once it has checked in, the missing authorization (FIS_AUTH_ERROR).
    aa_e2e(net-fcm-refused CODE 0
      MATCH "fcm : Firebase refuse \\(400\\), API key not valid.*fcm : jeton demandé à GmsCore.*fcm : jeton refusé, FIS_AUTH_ERROR"
      ARGS exec --system-server --push ${E}/data/fcm-no-project.json=/data/local/tmp/google-services.json
           --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_GMS_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
           ${S}/fcm-demo.apk aa.host.ProcessLauncher dev.anyandroid.fcm --probe aa.host.FcmProbe)
  endif()
  # With a system_server of its own (ADR-012 M2e): GmsCore restarting itself ("Module config
  # changed, forcing restart") no longer ends the run.
  # Meanwhile the Play Store's VpaService runs in the foreground (type systemExempted, allowed by
  # Google's power-save list): no application may crash.
  aa_e2e(process-gmscore-settings CODE 0 MATCH "cycle : googlesettings.ui.GoogleSettingsActivity.onResume"
    REJECT "plantage : "
    FRAME 1080x1920 "116,74,#5D5F68" "1006,74,#4C5E8B" "100,185,#4C5E8B" "900,185,#FAF8FE" "540,560,#FAF8FE"
          "97,390,#30323A" "540,1400,#EDEDF6"
    ARGS exec --system-server --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_GMS_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
         --input "after-frames 1\nsleep 40000\nsettle 5000\nquit"
         ${AA_GMS_CORE} aa.host.ProcessLauncher com.google.android.gms --action com.android.settings.action.EXTRA_SETTINGS)
  # "Sign in" opens Google's own add-account flow: AccountPickerActivity (getAccountsByFeatures
  # through the authenticator, its caller from getLaunchedFromPackage), addAccount on the
  # authenticator of another process (ACCOUNT_MANAGER as system_server), then the activities of
  # auth.uiflows (the "supervision" service, SetupWizard's provider on its own main Looper) up
  # to PreAddAccountActivity on screen. What it shows next depends on Google's servers: once the
  # device's checkin succeeds, Google's sign-in page in a WebView (MinuteMaidActivity), which
  # GmsCore cannot do without (WebView2, ADR-010).
  if(AA_WEBVIEW2_LOADER)
    # Its activities run in GmsCore's ".ui" process (ADR-012 M2c), as on a phone, and GmsCore's
    # main process is a child of a system_server of its own (exec --system-server, M2e): when
    # GmsCore restarts itself ("Module config changed, forcing restart"), the run goes on.
    aa_e2e(process-gmscore-add-account CODE 0 MATCH "cycle : auth.uiflows.addaccount.PreAddAccountActivity.onResume"
      ARGS exec --system-server --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_GMS_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
           --input "after-frames 1\nsleep 70000\nsettle 3000\ntap 910 600\nsleep 60000\nquit"
           ${AA_GMS_CORE} aa.host.ProcessLauncher com.google.android.gms --action com.android.settings.action.EXTRA_SETTINGS)
    set_tests_properties(e2e-process-gmscore-add-account PROPERTIES ENVIRONMENT "AA_WEBVIEW2_LOADER=${AA_WEBVIEW2_LOADER}")
    # ADR-011: the flow above runs GmsCore's android:process in their own Windows processes (main,
    # .persistent, .ui, .unstable), the default; this one keeps the single process of before
    # (exec --single-process), with its own paths (ProcessBinder, providers of other processes).
    aa_e2e(process-gmscore-add-account-single-process CODE 0 MATCH "cycle : auth.uiflows.addaccount.PreAddAccountActivity.onResume"
      ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_GMS_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
           --single-process --input "after-frames 1\nsleep 70000\nsettle 3000\ntap 910 600\nsleep 120000\nquit"
           ${AA_GMS_CORE} aa.host.ProcessLauncher com.google.android.gms --action com.android.settings.action.EXTRA_SETTINGS)
    set_tests_properties(e2e-process-gmscore-add-account-single-process PROPERTIES
      ENVIRONMENT "AA_WEBVIEW2_LOADER=${AA_WEBVIEW2_LOADER}")
  endif()
endif()
aa_e2e(native-load CODE 0 MATCH "libaa_elftls.so : chargée \\([0-9]+ Kio, 0 dépendances\\)"
  ARGS native load ${AA_ELF_TEST_DIR}/libaa_elftls.so)
aa_e2e(native-load-ie CODE 4 MATCH "TLS symbol \"ie\" in dlopened \"libaa_elftls_ie.so\" referenced from \"libaa_elftls_ie.so\" using IE access model"
  ARGS native load ${AA_ELF_TEST_DIR}/libaa_elftls_ie.so)
# A fault outside the library that causes it (host_fault.c), which no unwinder of Windows can follow: the process ends,
# after a report that names the library's function.
aa_e2e(native-host-fault CODE ANY
  ERROR_MATCH "F/libc: Fatal signal 11 \\(SIGSEGV\\), code 1, fault addr 0x10 .*#00 pc [0-9a-f]+  [^\n]*\n.*libaa_hostfault.so\\+0x[0-9a-f]+ \\(host_fault\\+"
  ARGS native load ${AA_ELF_TEST_DIR}/libaa_hostfault.so --call host_fault)
aa_e2e(native-call-nowhere CODE ANY
  ERROR_MATCH "F/libc: Fatal signal 11 \\(SIGSEGV\\), code 1, fault addr 0x20 .*#00 pc 0000000000000020  <unknown>\nF/DEBUG:   #01 pc [0-9a-f]+  libaa_hostfault.so\\+0x[0-9a-f]+ \\(call_nowhere\\+"
  ARGS native load ${AA_ELF_TEST_DIR}/libaa_hostfault.so --call call_nowhere)
aa_e2e(native-inspect CODE 0 MATCH "Verdict : INCOMPATIBLE"
  ARGS inspect ${S}/native-lib.apk)
aa_e2e(native-run-refused CODE 4
  ARGS run ${S}/native-lib.apk --yes --headless)
aa_e2e(run-requires-confirmation CODE 5
  ARGS run ${S}/basic-activity.apk --headless)
aa_e2e(planned-command CODE 3
  ARGS install ${S}/basic-activity.apk)

# G2 (optional): the same programs on AOSP's real libcore, extracted locally
# by `anyandroid image bootclasspath` (never stored in the repository).
set(AA_LIBCORE_DIR "" CACHE PATH "Libcore AOSP extraite (tests G2 facultatifs)")
if(AA_LIBCORE_DIR)
  aa_e2e(hello-libcore CODE 0 GOLDEN hello-exec.txt
    ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --libcore-only ${S}/hello-dex.apk com.anyandroid.samples.hello.Hello)
  aa_e2e(threads-libcore CODE 0 GOLDEN threads-exec.txt
    ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --libcore-only ${S}/threads-demo.apk com.anyandroid.samples.threads.Main)
  aa_e2e(libcore-demo CODE 0 GOLDEN libcore-demo.txt
    ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --libcore-only ${S}/libcore-demo.apk com.anyandroid.samples.libcore.Main)
  # java.util.zip (Deflater, Inflater, GZIP, CRC32, Adler32) on miniz.
  aa_e2e(zip-demo CODE 0 GOLDEN zip-demo.txt
    ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --libcore-only ${S}/zip-demo.apk com.anyandroid.samples.zip.Main)
  # Same program, its file system served from the system image (ADR-005).
  set(AA_SYSTEM_IMAGE "" CACHE FILEPATH "system.img d'Android (tests G2 facultatifs)")
  if(AA_SYSTEM_IMAGE)
    aa_e2e(libcore-demo-image CODE 0 GOLDEN libcore-demo.txt
      ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --libcore-only --system-image ${AA_SYSTEM_IMAGE}
           ${S}/libcore-demo.apk com.anyandroid.samples.libcore.Main)
    # ADR-006 J0: host code (javac + D8) on the real framework.
    if(AA_ANDROID_HOST)
      aa_e2e(host-probe CODE 0 GOLDEN host-probe.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/hello-dex.apk aa.host.Probe)
      # G2: the libcore paths added on 17 October (scatter-gather I/O, MethodHandle,
      # annotations and Proxy, time zones, residual POSIX) on the real libcore. The
      # golden is the output Android gives for this code.
      aa_e2e(host-libcore CODE 0 GOLDEN host-libcore.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/hello-dex.apk aa.host.LibcoreProbe)
      # G2: libcore's sockets on Winsock (loopback only), for an application holding
      # android.permission.INTERNET; host-libcore checks the refusal without it.
      aa_e2e(host-net CODE 0 GOLDEN host-net.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/net-demo.apk aa.host.NetProbe)
      # android.graphics.Picture, recorded then played on bitmaps, on pictures and at another size.
      aa_e2e(host-picture CODE 0 GOLDEN host-picture.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/hello-dex.apk aa.host.PictureProbe)
      # android.graphics.pdf.PdfRenderer on the PDF engine of the image, which runs as it is, in the namespace of its module:
      # pages drawn at several sizes, text, search, link, a form filled in, the document written and read again.
      aa_e2e(host-pdf CODE 0 GOLDEN host-pdf.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/hello-dex.apk aa.host.PdfProbe)
      # The drawing functions the Play Store and Gmail call: Path.addPath and PathIterator, regions,
      # outlines of text, bitmaps of every Config, render effects, variable fonts, the end of a
      # RenderNodeAnimator.
      aa_e2e(host-drawing CODE 0 GOLDEN host-drawing.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/hello-dex.apk aa.host.DrawingProbe)
      # G3: the "netstats" service (TrafficStats, NetworkStatsManager) on the traffic counted by the
      # bridge's sockets: a datagram to the loopback is not counted, one to TEST-NET-1 is (64
      # bytes, one packet); no interface known.
      aa_e2e(host-netstats CODE 0 GOLDEN host-netstats.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/net-demo.apk aa.host.ServicesProbe com.anyandroid.samples.net netstats)
      # G5: conscrypt (libjavacrypto on BoringSSL) through JCA and JSSE: digests, HMAC, AES-GCM,
      # AES-CBC, ChaCha20-Poly1305 (values checked against OpenSSL and pyca/cryptography), RSA,
      # ECDSA, ECDH, X.509, then TLS 1.3 by SSLEngine, by sockets on the loopback and HTTPS with
      # HttpsURLConnection, and a certificate the system trust store rejects. BoringSSL built
      # without assembly sees no AES instructions and prefers ChaCha20-Poly1305 where a device
      # with AES-NI or ARMv8 AES negotiates TLS_AES_128_GCM_SHA256.
      aa_e2e(host-crypto CODE 0 GOLDEN host-crypto.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/net-demo.apk aa.host.CryptoProbe)
      # G5: AndroidKeyStore on AnyAndroid's keystore2 (a software KeyMint over conscrypt), through
      # the framework's provider: AES-GCM and CBC, HMAC, ECDSA, ECDH, RSA OAEP and PKCS#1, KeyInfo,
      # KeyMint's refusals (purpose, attestation, StrongBox), aliases, certificate entries.
      aa_e2e(host-keystore CODE 0 GOLDEN host-keystore.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/net-demo.apk aa.host.KeystoreProbe)
      # G5: the app_search service through the framework's own AIDL requests and results: schema
      # (a type left out deleted), documents (unknown type refused), reads, ranked searches and
      # their pages, prefix and exact terms, namespaces, storage, removals, a caller whose package
      # is not its own.
      aa_e2e(host-appsearch CODE 0 GOLDEN host-appsearch.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/net-demo.apk aa.host.AppSearchProbe)
      # Processes (ADR-011, P1): a child process of the application boots its own runtime and
      # framework and links to this one by a named pipe.
      aa_e2e(host-processes CODE 0 GOLDEN host-processes.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/net-demo.apk aa.host.ProcessesProbe)
      # Native executables of an application (UNIXProcess.forkAndExec, anyandroid elf-exec): a PIE
      # of the device (exec_echo, pushed to /data/local/tmp) started with ProcessBuilder and
      # Runtime.exec, spoken to line by line on its pipes (its constructor, arguments, environment
      # and directory seen), its exit status, standard error separate and merged, end of input,
      # exit(), destroy(); the system's tools and PATH names stay refused (EACCES).
      aa_e2e(host-exec CODE 0 GOLDEN host-exec.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --push ${AA_ELF_TEST_DIR}/exec_echo_x86_64=/data/local/tmp/exec_echo
             ${S}/net-demo.apk aa.host.ExecProbe /data/local/tmp/exec_echo)
      if(AA_ARM64)
        # The same executable for AArch64, run by translation (ADR-013).
        aa_e2e(host-exec-arm64 CODE 0 GOLDEN host-exec-arm64.txt
          ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               --push ${AA_ELF_TEST_DIR}/exec_echo_arm64=/data/local/tmp/exec_echo
               ${S}/net-demo.apk aa.host.ExecProbe /data/local/tmp/exec_echo)
      endif()
      # G2: libcore's NIO channels (pipes, socket and datagram channels, the poll selector).
      aa_e2e(host-nio CODE 0 GOLDEN host-nio.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/net-demo.apk aa.host.NioProbe)
      # J10: android.database on SQLite 3.50.6 (the real SQLiteDatabase, connection pool, cursors
      # and CursorWindow of Android 17 over the bridge's natives and SQLite's VFS): constraints
      # and their messages, the LOCALIZED collation, type conversions, transactions, 3000 rows
      # of 1 KiB across several 2 MiB windows, persistence on reopening.
      aa_e2e(host-sqlite CODE 0 GOLDEN host-sqlite.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/hello-dex.apk aa.host.SqliteProbe)
      # The three image decoders of the real framework (ImagesProbe): BitmapFactory (bounds,
      # inSampleSize, inBitmap, densities, a descriptor read twice), BitmapRegionDecoder (regions
      # inside, across the edge and outside, into an inBitmap) and ImageDecoder (target size, crop,
      # the eight EXIF orientations, PostProcessor, allocation limit); GIF and WebP by Skia's
      # decoders: sizes, regions, cut files and OnPartialImageListener; Bitmap.compress to WebP,
      # read again, and what it refuses.
      set(image_push --push ${E}/data/media/image-48x32.gif=/data/local/tmp/image-48x32.gif
          --push ${E}/data/media/image-64x48.webp=/data/local/tmp/image-64x48.webp)
      aa_e2e(host-images CODE 0 GOLDEN host-images.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${image_push}
             ${S}/hello-dex.apk aa.host.ImagesProbe)
      # AnimatedImageDrawable in an ImageView of a real window (AnimatedImageProbe): a GIF of three
      # images of 1.5 s played twice, each colour waited for on the screen in turn, then the green
      # window that onAnimationEnd asks for (a colour missed or skipped fails wait-pixel). Then the same
      # file reduced, cropped, with a PostProcessor (the white band of the last frame), without end:
      # hidden, then stopped, it asks for no drawing. And android.graphics.Movie, off screen.
      set(colour "wait-pixel 540 900")
      set(once "${colour} #FD0000 60000\n${colour} #00FE00 60000\n${colour} #0000FE 60000")
      aa_e2e(process-animated-image CODE 0 GOLDEN process-animated-image.txt
        FRAME 1080x1920 "540,480,#204060" "540,1310,#FFFFFF" "540,1560,#FFFFFF" "540,1590,#204060"
        ARGS exec --input "after-frames 1\n${once}\n${once}\nwait-pixel 540 1880 #006400 60000\nwait-pixel 540 1880 #204060 90000\nquit"
             --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX} ${image_push}
             --push ${E}/data/media/image-colours-24x16.gif=/data/local/tmp/image-colours-24x16.gif
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.AnimatedImageProbe)
      # J3: the platform's services and natives as an application reaches them (PlatformProbe, run
      # in platform-demo's process once its activity is in the foreground): ShortcutManager,
      # sync adapters and settings, the content cache, StatsManager, SubscriptionManager,
      # OverlayManager (the image's overlays, disabled), StorageManager, SensorManager (none),
      # DrmManagerClient (no engine), Debug.getMemInfo, ContentResolver.getType, FileObserver,
      # the Binder identity, SQLite's LOCALIZED and PHONEBOOK collations, MediaCodec (no AC-3 codec)
      # and ActivityManager.getAppTasks, whose task ends the process.
      aa_e2e(host-platform CODE 0 GOLDEN host-platform.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.PlatformProbe)
      # /proc and /sys by Java (ProcProbe): each file agrees with what the framework says another way; what SELinux keeps
      # from an application is refused; no number of the machine's.
      aa_e2e(process-proc CODE 0 GOLDEN process-proc.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.ProcProbe)
      # The PC's network, made up so that the tests do not depend on it (host_network.cpp).
      set(aa_test_network "AA_HOST_NETWORK=interface eth0 1500 1|hint 3 1 0|address 10.0.2.15/24|gateway4 10.0.2.2|dns 10.0.2.3")
      set_tests_properties(e2e-host-platform PROPERTIES ENVIRONMENT "${aa_test_network}")
      # The PC's network changes (ConnectivityProbe): another DNS server, a metered connection, a sign-in page, a
      # doubt of Windows', the cable unplugged then back. The application hears ConnectivityManager's callbacks and
      # the CONNECTIVITY_ACTION broadcast; its requests wait, give up or are satisfied.
      aa_e2e(process-connectivity CODE 0 GOLDEN process-connectivity.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.ConnectivityProbe)
      set_tests_properties(e2e-process-connectivity PROPERTIES ENVIRONMENT "${aa_test_network}")
      # A job that needs a network waits for one, and stops when it goes (JobNetworkProbe).
      # The job service and the probe each have a thread: which one speaks first is not said.
      aa_e2e(process-job-network CODE 0 GOLDEN process-job-network.txt UNORDERED "réseau (revenu|perdu), "
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/jobs-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.jobs --probe aa.host.JobNetworkProbe)
      set_tests_properties(e2e-process-job-network PROPERTIES ENVIRONMENT "${aa_test_network}")
      # The device's language and time zone (RegionProbe): none set, as on a device never configured
      # (en-US, GMT); then French in Paris: Locale, TimeZone, resources, dates and numbers of the
      # real framework, and what RuntimeInit.commonInit gives each process.
      aa_e2e(process-region-default CODE 0 GOLDEN process-region-default.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.RegionProbe)
      aa_e2e(process-region CODE 0 GOLDEN process-region.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --timezone Europe/Paris --locale fr-FR
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.RegionProbe)
      # An exception nothing catches (CrashProbe): Thread.dispatchUncaughtException, RuntimeInit's
      # handlers and IActivityManager.handleApplicationCrash. The process ends, its activity leaves
      # the history, and the run ends with it, as an error of the application (1).
      aa_e2e(process-crash CODE 1 GOLDEN process-crash.txt
        ERROR_MATCH "E/AndroidRuntime: FATAL EXCEPTION: fil-fautif\nProcess: com.anyandroid.samples.platform, PID: [0-9]+\njava.lang.IllegalStateException: essai de plantage\n"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.CrashProbe)
      aa_e2e(process-crash-single-process CODE 1 GOLDEN process-crash-single-process.txt
        ARGS exec --single-process --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.CrashProbe)
      # The probe's own line ("plantage : attendu") comes from its thread: the tap may be faster on a busy PC.
      # ... on the main thread, as a second screen comes to the foreground: that screen and the
      # first one, not stopped yet, leave the history (finishTopCrashedActivities).
      aa_e2e(process-crash-on-resume CODE 1 GOLDEN process-crash-on-resume.txt UNORDERED "plantage : attendu"
        ERROR_MATCH "Force finishing activity com.anyandroid.samples.nav/.DetailActivity[^\n]*\n[^\n]*Force finishing activity com.anyandroid.samples.nav/.MainActivity"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 1500\ntap 540 261\nsettle 9000\nquit"
             ${S}/two-screens.apk aa.host.ProcessLauncher com.anyandroid.samples.nav --probe aa.host.CrashProbe$OnResume)
      # ... a moment later, the first screen stopped: it comes back alone, in a new process.
      aa_e2e(process-crash-second-screen CODE 0 GOLDEN process-crash-second-screen.txt UNORDERED "plantage : attendu"
        ERROR_MATCH "Force finishing activity com.anyandroid.samples.nav/.DetailActivity"
        FRAME 1080x1920 "540,28,#1A1B20" "245,77,#E1E1E2" "27,177,#EDEDF6" "670,261,#30323A" "540,1000,#EDEDF6"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 1500\ntap 540 261\nsettle 8000\nquit"
             ${S}/two-screens.apk aa.host.ProcessLauncher com.anyandroid.samples.nav --probe aa.host.CrashProbe)
      # ... and gets back the state it had saved as it stopped (onSaveInstanceState): the counter
      # that rotation-demo keeps there, 0 at first, then 1.
      aa_e2e(process-crash-state CODE 0 GOLDEN process-crash-state.txt UNORDERED "plantage : attendu"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 1500\ntap 500 500\nsettle 8000\nquit"
             ${S}/rotation-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.rotation --probe aa.host.CrashProbe)
      # MediaCodec decoding (MediaCodecProbe): the real MediaCodec, MediaCodecList and
      # MediaCodecInfo of Android 17 over the bridge's decoders on Media Foundation, fed an AAC LC
      # tone and five H.264 pictures (the bytes of tests/e2e/data/media, held by the probe; see
      # tests/unit/test_media_codec.cpp) as from an extractor: the codec list and
      # findDecoderForFormat, codec names and aliases, synchronous decoding with
      # getInputBuffer/getOutputBuffer and with the buffer arrays, a codec config buffer, NV12
      # output, the asynchronous mode (setCallback). The CRC-32 of the pictures are those of
      # FFmpeg's decoding. Skipped where Windows has no Media Foundation (AA_NO_MEDIA_FOUNDATION=1
      # reproduces it).
      aa_e2e(host-media-codec CODE 0 GOLDEN host-media-codec.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/hello-dex.apk aa.host.MediaCodecProbe)
      set_tests_properties(e2e-host-media-codec PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      # OpenGL ES (ADR-014, GL1) through the real framework (GlProbe, in platform-demo's process):
      # a GLSurfaceView of GLES 2.0 (EGL10 over EGLImpl, its GLThread) as the activity's content,
      # cleared to teal with a red triangle (a shader without #version, vertices in a direct
      # FloatBuffer), read back at eglSwapBuffers into the SurfaceView's buffer queue and shown
      # through its window's transparent region. Skipped without an OpenGL driver (the CI).
      aa_e2e(process-gl-triangle CODE 0
        MATCH "gl : OpenGL ES 3.0 AnyAndroid; programme lié ; glGetError 0"
        FRAME 1080x1920 "540,1100,#FF0000" "100,1700,#008080" "540,300,#008080" "1000,1400,#008080" "540,60,#1A1B20"
        ARGS exec --input "after-frames 1\nsleep 8000\nquit" --bootclasspath ${AA_LIBCORE_DIR}
             --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.GlProbe)
      set_tests_properties(e2e-process-gl-triangle PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      # GLES 3.0 (ADR-014, GL2; Gl3Probe): "#version 300 es" shaders, a vertex array object, a
      # buffer object filled through glMapBufferRange, a 2x2 Bitmap (red, green, blue, white)
      # uploaded by GLUtils.texImage2D and drawn full-screen with nearest filtering: one colour per
      # quadrant; glGetStringi. Skipped without an OpenGL driver.
      aa_e2e(process-gl-texture CODE 0
        MATCH "gl3 : OpenGL ES 3.0 AnyAndroid ; première extension GL_OES_element_index_uint ; programme lié tampon projeté ; glGetError 0"
        FRAME 1080x1920 "270,600,#FF0000" "810,600,#00FF00" "270,1500,#0000FF" "810,1500,#FFFFFF"
        ARGS exec --input "after-frames 1\nsleep 8000\nquit" --bootclasspath ${AA_LIBCORE_DIR}
             --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.Gl3Probe)
      set_tests_properties(e2e-process-gl-texture PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      # android.opengl.EGL14 driven directly, without GLSurfaceView (ADR-014, GL2; Egl14Probe):
      # display, GLES 2 configuration, context, a 4x4 pbuffer cleared green and read back by
      # glReadPixels, then a SurfaceView's surface as a window surface, cleared purple and swapped.
      aa_e2e(process-gl-egl14 CODE 0
        MATCH "egl14 : EGL 1.4, configuration 8888, pbuffer 00FF00FF, contexte courant true, fenêtre de 1080 pixels échangée true, EGL_NO_SURFACE EGLSurface, eglGetError 0x3000"
        FRAME 1080x1920 "540,1000,#800080" "100,1800,#800080" "540,60,#1A1B20"
        ARGS exec --input "after-frames 1\nsleep 6000\nquit" --bootclasspath ${AA_LIBCORE_DIR}
             --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.Egl14Probe)
      set_tests_properties(e2e-process-gl-egl14 PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      # Around the GL calls (ADR-014; GlChecksProbe): EGL 1.5 fences, EGLExt, the sizes AOSP's
      # bindings check and their exceptions, names of several values read into a buffer, vertices
      # whose buffer only the driver still knows, the vertex arrays of OpenGL ES 1.x.
      aa_e2e(process-gl-checks CODE 0 GOLDEN process-gl-checks.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.GlChecksProbe)
      set_tests_properties(e2e-process-gl-checks PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      # android.graphics.SurfaceTexture (ADR-014; SurfaceTextureProbe) with each producer: a Canvas, an
      # EGL window surface (eglPresentationTimeANDROID) and MediaCodec, its images drawn as external
      # textures through their transform and read back; onFrameAvailable, images replaced while they
      # wait, attaching and detaching, the exceptions. Skipped without an OpenGL driver or Media
      # Foundation.
      aa_e2e(process-surface-texture CODE 0 GOLDEN process-surface-texture.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.SurfaceTextureProbe)
      set_tests_properties(e2e-process-surface-texture PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      # Surfaces made from a SurfaceControl (SurfaceControlProbe), under a SurfaceView's own (blue): a layer drawn
      # red, resized by a transaction then drawn green, one drawn yellow over it, one drawn white then removed, one filled
      # by an ImageWriter (magenta), whose image of another size is refused.
      aa_e2e(process-surface-control CODE 0
        MATCH "ImageWriter vers une fenêtre : 3000200 puis 2000100.*surfaces de couches : 300x200 100x100 300x200 puis 500x200, copie valide true, producteur retenu true puis false.*après destroy : false, l'autre surface de la couche true"
        FRAME 1080x1920 "110,360,#00FF00" "590,540,#00FF00" "200,450,#FFFF00" "90,360,#0000FF" "610,540,#0000FF" "200,800,#0000FF"
              "110,1160,#FF00FF" "390,1340,#FF00FF" "410,1200,#0000FF"
        ARGS exec --input "after-frames 1\nsleep 3000\nquit" --bootclasspath ${AA_LIBCORE_DIR}
             --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.SurfaceControlProbe)
      # The framework's VideoView (VideoViewProbe) plays an MP4 with sound to its end, at the video's
      # shape in the view; its last picture (white, blue / green, red) stays. Skipped without Media
      # Foundation, as the next one.
      set(video_push --push ${E}/data/media/quadrants-sine440.mp4=/data/local/tmp/quadrants-sine440.mp4)
      aa_e2e(process-video-view CODE 0
        MATCH "VideoView : 96x64, 2000 ms, pistes 1 2 ; lue en 2 s environ, position à la fin finale"
        FRAME 1080x1920 "10,157,#FFFFFF" "1069,157,#0100FF" "10,856,#00FF01" "1069,856,#FF0000" "540,880,#800080"
        ARGS exec --input "after-frames 1\nwait-pixel 540 880 #800080 60000\nsettle 300\nquit" --bootclasspath ${AA_LIBCORE_DIR}
             --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX} ${video_push}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.VideoViewProbe)
      set_tests_properties(e2e-process-video-view PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      # The same with the decoders of external/ (libvpx, dav1d, libhevc) and m4v_h263: WebM with Opus sound, MP4 with
      # AAC sound. Without Media Foundation the MP4's pictures would play alone: WebM never skips.
      foreach(clip vp8.webm vp9.webm av1.mp4 hevc.mp4 mpeg4.mp4 h263.3gp)
        string(REGEX REPLACE "[.].*" "" codec ${clip})
        set(blue "#0100FF")
        set(green "#00FF01")
        set(red "#FF0000")
        if(codec STREQUAL "av1")
          set(blue "#0001FD")
        endif()
        set(size 96x64)
        set(bottom 856)
        set(below 880)
        if(codec STREQUAL "h263")  # one of the format's own sizes, higher in the view
          set(size 176x144)
          set(blue "#0000FF")
          set(green "#01FE00")
          set(red "#FE0000")
          set(bottom 1015)
          set(below 1100)
        endif()
        aa_e2e(process-video-view-${codec} CODE 0
          MATCH "VideoView : ${size}, 200[08] ms, pistes 1 2 ; lue en 2 s environ, position à la fin finale"
          FRAME 1080x1920 "10,157,#FFFFFF" "1069,157,${blue}" "10,${bottom},${green}" "1069,${bottom},${red}" "540,${below},#800080"
          ARGS exec --input "after-frames 1\nwait-pixel 540 ${below} #800080 60000\nsettle 300\nquit" --bootclasspath ${AA_LIBCORE_DIR}
               --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               --push ${E}/data/media/quadrants-${clip}=/data/local/tmp/quadrants-${clip}
               ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.VideoViewProbe)
      endforeach()
      # MediaMetadataRetriever and MediaCodec on Surfaces (VideoCodecsProbe.run): six SurfaceViews, one per
      # format, each picture at its time.
      set(codecs_push)
      foreach(f testsrc2-vp8.webm testsrc2-vp9.mp4 testsrc2-vp9-10.mp4 testsrc2-av1.mp4 testsrc2-av1-10.mp4 testsrc2-av1-gray.mp4
                testsrc2-av1-422.mp4 testsrc2-av1-444.mp4 testsrc2-av1-444-10.mp4 testsrc2-hevc-b.mp4 testsrc2-mpeg4.mp4 testsrc2-h263.3gp
                quadrants-vp8.webm quadrants-vp9.webm quadrants-av1.mp4 quadrants-hevc.mp4 quadrants-mpeg4.mp4 quadrants-h263.3gp)
        list(APPEND codecs_push --push ${E}/data/media/${f}=/data/local/tmp/${f})
      endforeach()
      aa_e2e(process-video-codecs CODE 0 GOLDEN process-video-codecs.txt
        UNORDERED "com[.]android[.]providers[.]media"
        FRAME 1080x1920 "100,200,#FFFFFF" "400,200,#0100FF" "640,200,#FFFFFF" "940,200,#0100FF" "100,600,#00FF01" "400,600,#FF0000"
              "640,600,#00FF03" "940,600,#FF0000" "100,760,#FFFFFF" "400,760,#0100FF" "640,760,#FFFFFF" "940,760,#0100FF"
              "100,1200,#00FF01" "400,1200,#FF0002" "640,1200,#00FF01" "940,1200,#FF0000" "100,1320,#FFFFFF" "400,1320,#0100FF"
              "640,1320,#FFFFFF" "940,1320,#0000FF" "100,1750,#00FF01" "400,1750,#FF0000" "640,1750,#01FE00" "940,1750,#FE0000"
              "540,1870,#800080"
        ARGS exec --input "after-frames 1\nwait-pixel 540 1870 #800080 60000\nsettle 300\nquit" --bootclasspath ${AA_LIBCORE_DIR}
             --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX} ${codecs_push}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.VideoCodecsProbe)
      # MediaCodec's buffers and Images, a flush, the asynchronous mode (VideoCodecsProbe.main): the CRC-32
      # are those of tests/unit/test_media_video.cpp.
      aa_e2e(host-media-video CODE 0 GOLDEN host-media-video.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${codecs_push} ${S}/hello-dex.apk aa.host.VideoCodecsProbe)
      # MediaPlayer on a SurfaceTexture that the probe reads (MediaPlayerProbe): size, tracks, the ways to
      # seek, pause, the end, looping, no surface, stop and prepare, reset. Skipped without an OpenGL driver.
      # setDataSource starts MediaProvider in its own process (as process-sound): what it prints comes
      # when it is ready, before or after the first answers of the player.
      aa_e2e(process-media-player-video CODE 0 GOLDEN process-media-player-video.txt
        UNORDERED "com[.]android[.]providers[.]media"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX} ${video_push}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.MediaPlayerProbe)
      set_tests_properties(e2e-process-media-player-video PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      # MediaCodec on a SurfaceView (VideoProbe): setOutputSurface from a placeholder, pictures
      # released with their time, onFrameRendered; the clip (red, green / blue, white) turned 90
      # degrees clockwise by KEY_ROTATION and stretched over the view. Skipped without Media Foundation.
      aa_e2e(process-video CODE 0
        MATCH "vidéo : 96x64, format 0x7f000789, couleurs 1 2 3, rotation 90, tampon aucun, taille annoncée 1 ; fenêtre 1080x[0-9]+ ; images montrées 0 100 200 ms, dans l'ordre true, jamais en avance true"
        FRAME 1080x1920 "200,700,#0100FF" "880,700,#FF0000" "200,1700,#FFFFFF" "880,1700,#00FF01"
        ARGS exec --input "after-frames 1\nsleep 8000\nquit" --bootclasspath ${AA_LIBCORE_DIR}
             --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.VideoProbe)
      set_tests_properties(e2e-process-video PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      # The same clip through a SurfaceTexture, drawn by the application's OpenGL ES over a
      # SurfaceView (VideoTextureProbe). Skipped without an OpenGL driver or Media Foundation.
      aa_e2e(process-video-texture CODE 0
        MATCH "vidéo : plusieurs images dessinées dans 1080x[0-9]+, dernière à 200 ms, échangée true, glGetError 0x0"
        FRAME 1080x1920 "200,700,#FF0000" "880,700,#00FF01" "200,1700,#0100FF" "880,1700,#FFFFFF"
        ARGS exec --input "after-frames 1\nsleep 8000\nquit" --bootclasspath ${AA_LIBCORE_DIR}
             --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.VideoTextureProbe)
      set_tests_properties(e2e-process-video-texture PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      # MessageQueue.addOnFileDescriptorEventListener (FdEventsProbe): the read end of a pipe
      # watched by the main Looper, the bytes another thread writes read on the looper thread
      # (EVENT_INPUT), the end of the stream once the writer closes, the listener then removed;
      # a regular file refused as epoll refuses it (never signalled).
      aa_e2e(host-fd-events CODE 0
        MATCH "descripteurs : événement INPUT, lu « bonjour » sur le fil principal\ndescripteurs : fin du flux après 2 événements, écouteur retiré"
        ERROR_MATCH "Error adding epoll events for fd [0-9]+: Operation not permitted"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/hello-dex.apk aa.host.FdEventsProbe)
      # MediaExtractor (MediaExtractorProbe): the real MediaExtractor and MediaFormat of Android 17
      # over the bridge's MP4 and ADTS extractors (no Media Foundation involved), on the files of
      # tests/e2e/data/media (see tests/unit/test_media_extractor.cpp) in /data/local/tmp:
      # the track formats (csd-0/csd-1 of the avcC, the esds's AudioSpecificConfig, durations,
      # profiles), the samples of both tracks in time order with their flags, the end of the
      # stream, seekTo in its three modes, a path, a descriptor (closed after setDataSource, and
      # with an offset), a MediaDataSource (closed at release), a heap buffer with an offset, and
      # the JNI's exceptions.
      # (The probe writes the M4A, ADTS and H.264 files from its bytes.)
      set(media_push --push ${E}/data/media/testsrc2-sine440.mp4=/data/local/tmp/testsrc2-sine440.mp4
                     --push ${E}/data/media/testsrc2-sine440.mkv=/data/local/tmp/testsrc2-sine440.mkv)
      aa_e2e(host-media-extractor CODE 0 GOLDEN host-media-extractor.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${media_push} ${S}/hello-dex.apk aa.host.MediaExtractorProbe)
      # The same tracks played through MediaCodec as an application does (readSampleData into
      # the codec's input buffers): the first picture is FFmpeg's (CRC-32 26f85dc8, as in
      # host-media-codec). Skipped without Media Foundation.
      aa_e2e(host-media-extractor-decode CODE 0 GOLDEN host-media-extractor-decode.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${media_push} ${S}/hello-dex.apk aa.host.MediaExtractorProbe decode)
      set_tests_properties(e2e-host-media-extractor-decode PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      # The silence of AAC's encoder (Mp4Probe): an edit list, the same with a mdhd that counts the last
      # samples, and iTunes' iTunSMPB comment, by MediaExtractor (encoder-delay, encoder-padding, times
      # from -23219 us, seekTo in its three modes) then MediaCodec: 22528 then 22050 samples of the
      # 440 Hz sine, as loud at both ends as in between. The numbers are those of
      # tests/unit/test_media_gapless.cpp. Skipped without Media Foundation.
      set(mp4_push)
      foreach(f sine440-delay.m4a sine440-frag-sidx.m4a testsrc2-sine440-frag.mp4)
        list(APPEND mp4_push --push ${E}/data/media/${f}=/data/local/tmp/${f})
      endforeach()
      aa_e2e(host-media-gapless CODE 0 GOLDEN host-media-gapless.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${mp4_push} ${S}/hello-dex.apk aa.host.Mp4Probe gapless)
      set_tests_properties(e2e-host-media-gapless PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      # Fragmented MP4 (Mp4Probe fragments): a sound of five fragments with a sidx (seekTo goes to its
      # segments), the same cut in its fourth one, and pictures with a sound without sidx (seekTo goes
      # to the start), by MediaExtractor then MediaCodec: 23552 samples of the 440 Hz sine, 5 pictures
      # whose first is the one of host-media-extractor-decode. The numbers are those of
      # tests/unit/test_media_fragments.cpp. Skipped without Media Foundation.
      aa_e2e(host-media-fragments CODE 0 GOLDEN host-media-fragments.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${mp4_push} ${S}/hello-dex.apk aa.host.Mp4Probe fragments)
      set_tests_properties(e2e-host-media-fragments PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      # MediaPlayer on the same files, from platform-demo in the foreground (Mp4Probe.run): their durations,
      # played to the end, the position behind it.
      aa_e2e(process-media-player-mp4 CODE 0 GOLDEN process-media-player-mp4.txt
        UNORDERED "com[.]android[.]providers[.]media"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${mp4_push} ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform
             --probe aa.host.Mp4Probe)
      set_tests_properties(e2e-process-media-player-mp4 PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      # ToneGenerator (ToneProbe): a key of the dial pad, a double beep, no volume, an unknown tone, a released one;
      # then what the output rendered of them.
      aa_e2e(host-tone-generator CODE 0 GOLDEN host-tone-generator.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --audio-summary ${S}/hello-dex.apk aa.host.ToneProbe)
      # MediaMuxer (MediaMuxerProbe): the MP4 above copied sample by sample, turned and given a place; its sound alone;
      # a cut; and what is refused. The files written are read back by MediaExtractor.
      aa_e2e(host-media-muxer CODE 0 GOLDEN host-media-muxer.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${media_push} ${S}/hello-dex.apk aa.host.MediaMuxerProbe)
      # MediaCodec's encoders (MediaEncoderProbe): a tone and pictures of four colours encoded by AAC LC and H.264 (HEVC,
      # which is a Windows extension, apart), written by MediaMuxer, read back by MediaExtractor and decoded: frequency,
      # level, colours, number, times and key frames; I420, NV12 and getInputImage; the asynchronous mode; a key frame
      # and a bitrate asked for on the way; input surfaces drawn by a Canvas (one persistent, for two encoders) and by
      # OpenGL with eglPresentationTimeANDROID; the capabilities and what is refused. Skipped without the encoder.
      foreach(mode "" -hevc -gl)
        string(REPLACE "-" "" what "${mode}")
        aa_e2e(host-media-encoder${mode} CODE 0 GOLDEN host-media-encoder${mode}.txt
          ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${S}/hello-dex.apk aa.host.MediaEncoderProbe ${what})
        set_tests_properties(e2e-host-media-encoder${mode} PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      endforeach()
      # ImageReader (ImageReaderProbe): pictures drawn by a Canvas, read back plane by plane in five formats; those that
      # wait, the limit on those acquired, an image detached, a closed image and a closed reader.
      aa_e2e(host-image-reader CODE 0 GOLDEN host-image-reader.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/hello-dex.apk aa.host.ImageReaderProbe)
      # ImageWriter (ImageWriterProbe): images filled by the application, read by an ImageReader in the same buffers, and
      # an image passed on from one reader to another; the free places, what is told of them, and a reader gone.
      aa_e2e(host-image-writer CODE 0 GOLDEN host-image-writer.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/hello-dex.apk aa.host.ImageWriterProbe)
      # MediaMetadataRetriever and ThumbnailUtils (RetrieverProbe), from platform-demo: the tags and covers of a video
      # and of a song whose texts are in an old encoding, a descriptor with an offset, a MediaDataSource, the
      # errors; then the pictures by time, by number, scaled, in RGB_565, turned as the file says (skipped without
      # Media Foundation). The numbers are those of tests/unit/test_media_retriever.cpp.
      set(retriever_push)
      foreach(f numbered-tags.mp4 cyrillic-tags.mp3 testsrc2-sine440.mp4)
        list(APPEND retriever_push --push ${E}/data/media/${f}=/data/local/tmp/${f})
      endforeach()
      aa_e2e(process-media-retriever CODE 0 GOLDEN process-media-retriever.txt
        UNORDERED "com[.]android[.]providers[.]media"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${retriever_push} ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform
             --probe aa.host.RetrieverProbe)
      set_tests_properties(e2e-process-media-retriever PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      # MP3 (Mp3Probe): MediaExtractor on a constant bit rate, a Xing table and an ID3v2 tag with
      # LAME's Info frame (formats, samples, seekTo in its three modes), bytes that are no MP3, then
      # MediaCodec's c2.android.mp3.decoder: 22050 samples of the 440 Hz sine, encoder delay and
      # padding taken off (24192 without LAME's tag). The numbers are those of
      # tests/unit/test_media_mp3.cpp. Media Foundation is not involved: never skipped.
      set(mp3_push)
      foreach(f sine440-cbr48 sine440-vbr-xing sine440-info-id3)
        list(APPEND mp3_push --push ${E}/data/media/${f}.mp3=/data/local/tmp/${f}.mp3)
      endforeach()
      aa_e2e(host-media-mp3 CODE 0 GOLDEN host-media-mp3.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${mp3_push} ${S}/hello-dex.apk aa.host.Mp3Probe)
      # MediaPlayer on the same files (Mp3Probe.run): their duration (the table's 21 frames), and played to
      # the end, at 500 ms, those of the sine: without LAME's tag, 548. What reaches the output is in
      # process-sound.
      aa_e2e(process-media-player-mp3 CODE 0 GOLDEN process-media-player-mp3.txt
        UNORDERED "com[.]android[.]providers[.]media"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR}
             --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX} ${mp3_push}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.Mp3Probe)
      # AMR (AmrProbe): MediaExtractor on narrow and wide band, alone and in 3GPP, and on frames of changing sizes
      # (formats, samples, seekTo in its three modes), broken files, then c2.android.amrnb.decoder and
      # c2.android.amrwb.decoder: 160 and 320 samples a frame, the 440 Hz sine; then MediaPlayer on the same files.
      # Media Foundation is not involved: never skipped.
      set(amr_push)
      foreach(f sine440-amrnb.amr sine440-amrwb.awb sine440-amrnb.3gp sine440-amrwb.3gp amrnb-dtx.amr)
        list(APPEND amr_push --push ${E}/data/media/${f}=/data/local/tmp/${f})
      endforeach()
      aa_e2e(host-media-amr CODE 0 GOLDEN host-media-amr.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${amr_push} ${S}/hello-dex.apk aa.host.AmrProbe)
      aa_e2e(process-media-player-amr CODE 0 GOLDEN process-media-player-amr.txt
        UNORDERED "com[.]android[.]providers[.]media"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR}
             --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX} ${amr_push}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.AmrProbe)
      # Ogg and WAV (OggWavProbe): MediaExtractor on Vorbis and Opus files and on two sounds of the system
      # image (formats, samples, seekTo in its three modes), broken ones, then MediaCodec's
      # c2.android.vorbis.decoder: 22050 samples of the 440 Hz sine, 4512 and 11053 of the image's
      # files; c2.android.opus.decoder: CELT, SILK, 5.1 (26, 9 and 13 packets less the 312 samples of the
      # delay), from 250 ms on, its headers in one buffer. Then the same on WAV files of five encodings, 2000 samples each, and on one written by
      # the probe, through c2.android.raw.decoder. The numbers are those of
      # tests/unit/test_media_ogg_wav.cpp and of ffprobe. Media Foundation is not involved: never skipped.
      set(ogg_push)
      foreach(f sine440-vorbis.ogg sine440-vorbis-stereo.ogg sine440-opus.opus sine440-opus-silk.opus tones-opus-5.1.opus
                sine440-u8.wav sine440-s16.wav sine440-s24.wav sine440-s32.wav sine440-f32.wav)
        list(APPEND ogg_push --push ${E}/data/media/${f}=/data/local/tmp/${f})
      endforeach()
      aa_e2e(host-media-ogg-wav CODE 0 GOLDEN host-media-ogg-wav.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${ogg_push} ${S}/hello-dex.apk aa.host.OggWavProbe)
      # MediaPlayer on some of them, from platform-demo in the foreground (OggWavProbe.run): duration,
      # getTrackInfo (one sound track), played to the end.
      aa_e2e(process-media-player-ogg-wav CODE 0 GOLDEN process-media-player-ogg-wav.txt
        UNORDERED "com[.]android[.]providers[.]media"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${ogg_push} ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform
             --probe aa.host.OggWavProbe)
      # FLAC (FlacProbe): MediaExtractor, which decodes it, on 16 bits stereo and 24 bits mono (formats,
      # samples, seekTo in its three modes), files refused, cut or damaged, then MediaCodec on the raw
      # track, and c2.android.flac.decoder on the frames, 16-bit and float: 14994 and 4800 samples of the
      # 440 Hz sine. The numbers are those of tests/unit/test_media_flac.cpp. Never skipped.
      set(flac_push)
      foreach(f sine440-s16.flac sine440-s24.flac)
        list(APPEND flac_push --push ${E}/data/media/${f}=/data/local/tmp/${f})
      endforeach()
      aa_e2e(host-media-flac CODE 0 GOLDEN host-media-flac.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${flac_push} ${S}/hello-dex.apk aa.host.FlacProbe)
      # MediaPlayer on the same files, from platform-demo in the foreground (FlacProbe.run).
      aa_e2e(process-media-player-flac CODE 0 GOLDEN process-media-player-flac.txt
        UNORDERED "com[.]android[.]providers[.]media"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${flac_push} ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform
             --probe aa.host.FlacProbe)
      # Matroska and WebM (MatroskaProbe): MediaExtractor on H.264 with AAC, VP9 (10 bits, HDR) with Opus,
      # HEVC, and Opus, Vorbis, FLAC and MP3 alone (formats, samples, seekTo in its three modes for each
      # track), files cut or broken, then the sounds through MediaCodec: 24648, 14994... samples of the
      # 440 Hz sine. The numbers are ffprobe's and those of tests/unit/test_media_mkv.cpp. Media Foundation is
      # not involved: never skipped.
      set(mkv_push)
      foreach(f testsrc2-sine440.mkv testsrc2-vp9-opus.webm testsrc2-hevc.mkv sine440-opus.webm sine440-vorbis-live.webm
                sine440-flac.mka sine440-mp3.mka)
        list(APPEND mkv_push --push ${E}/data/media/${f}=/data/local/tmp/${f})
      endforeach()
      aa_e2e(host-media-matroska CODE 0 GOLDEN host-media-matroska.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${mkv_push} ${S}/hello-dex.apk aa.host.MatroskaProbe)
      # MediaPlayer on the sounds, and on the VP9 file, whose pictures have no surface, from platform-demo
      # in the foreground (MatroskaProbe.run).
      aa_e2e(process-media-player-matroska CODE 0 GOLDEN process-media-player-matroska.txt
        UNORDERED "com[.]android[.]providers[.]media"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${mkv_push} ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform
             --probe aa.host.MatroskaProbe)
      # MediaPlayer on AAC files (an M4A, an ADTS stream, an MP4 and the same in Matroska, whose pictures have no surface and
      # last longer than its sound), from platform-demo in the foreground (MediaExtractorProbe.run):
      # prepared through the extractor and MediaCodec's AAC decoder, their duration, played to the end. Skipped without Media
      # Foundation.
      aa_e2e(process-media-player-aac CODE 0 MATCH "MediaPlayer sine440-mono-44k.m4a : durée 232 ms, pistes 2 und, en lecture après start true, lue jusqu'au bout true\nMediaPlayer sine440-mono-44k.aac : durée 232 ms, pistes 2 und, en lecture après start true, lue jusqu'au bout true\nMediaPlayer testsrc2-sine440.mp4 : durée 500 ms, pistes 1 und, 2 und, en lecture après start true, lue jusqu'au bout true\nMediaPlayer testsrc2-sine440.mkv : durée 500 ms, pistes 1 und, 2 und, en lecture après start true, lue jusqu'au bout true"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${media_push} ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform
             --probe aa.host.MediaExtractorProbe)
      set_tests_properties(e2e-process-media-player-aac PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      # Frame metrics listeners of a window drawn in software: known once added, unknown once removed.
      aa_e2e(process-frame-metrics CODE 0
        MATCH "mesures d'images : avant IllegalArgumentException, ajouté puis retiré, encore IllegalArgumentException"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/basic-activity.apk aa.host.ProcessLauncher com.anyandroid.samples.basic --probe aa.host.FrameMetricsProbe)
      # The clipboard (ClipboardService) through the framework's ClipboardManager, from
      # platform-demo in the foreground (ClipboardProbe): a text clip set, read back with its
      # description, a clip without item refused ("No items"), the system-only methods and
      # another package's name refused (SecurityException), the clip cleared; the listener
      # called on the main Looper for both changes, then no more once removed.
      aa_e2e(process-clipboard CODE 0
        MATCH "presse-papiers : écouteur ajouté : oui\npresse-papiers : au départ : hasPrimaryClip false, getPrimaryClip null\npresse-papiers : copie : hasPrimaryClip true, hasText true\npresse-papiers : collage : « Bonjour du presse-papiers », 1 élément\npresse-papiers : description : étiquette « étiquette », type text/plain, text/\\* true, horodatée true\npresse-papiers : clip sans élément refusé : IllegalArgumentException \\(No items\\)\npresse-papiers : source \\(SET_CLIP_SOURCE\\) : SecurityException \\(Access denied, requires: android.permission.SET_CLIP_SOURCE\\)\npresse-papiers : notifications d'accès \\(MANAGE_CLIPBOARD_ACCESS_NOTIFICATION\\) : SecurityException \\(areClipboardAccessNotificationsEnable requires permission MANAGE_CLIPBOARD_ACCESS_NOTIFICATION\\)\npresse-papiers : paquet d'autrui : SecurityException \\(Package android does not belong to [0-9]+\\)\npresse-papiers : effacement : hasPrimaryClip false, hasText false, getPrimaryClip null\n.*presse-papiers : écouteur : 2 appels \\(copie et effacement\\), sur le fil principal true\n.*presse-papiers : écouteur retiré : 2 appels après une nouvelle copie"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.ClipboardProbe)
      # The PC's keyboard (KeyboardProbe): a French layout, then a Russian one chosen while the application runs. Typed in
      # a text field: capitals, an accented letter, a dead key then its letter, AltGr, copy, paste and undo by Ctrl.
      aa_e2e(process-keyboard CODE 0 GOLDEN process-keyboard.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nwait-pixel 540 1800 #2E7D32 60000\nsleep 1000\nkeys A\nkeys SHIFT+A\nkeys KEYCODE_2\nkeys LEFT_BRACKET\nkeys E\nkeys ALTGR+E\nkeys CTRL+A\nkeys CTRL+C\nkeys MOVE_END\nkeys CTRL+V\nkeys CTRL+Z\nkeys W 300\nsettle 200\nkeyboard ${CMAKE_CURRENT_SOURCE_DIR}/e2e/data/keyboards/russian.kcm\nsettle 200\nkeys Q\nkeys KEYCODE_2\nsettle 200\nquit"
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.KeyboardProbe)
      set_tests_properties(e2e-process-keyboard PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]"
        ENVIRONMENT "AA_HOST_KEYBOARD=${CMAKE_CURRENT_SOURCE_DIR}/e2e/data/keyboards/french.kcm")
      # The PC's mouse (MouseProbe) over a view then a text field: hover, right and middle buttons, the context click, the
      # wheel, the pointer's shapes, then two fingers of a touchscreen and a touchpad's pinch.
      aa_e2e(process-mouse CODE 0 GOLDEN process-mouse.txt
        ERROR_MATCH "pointeur de la souris : 1002\n.*pointeur de la souris : 1008\n.*pointeur de la souris : 1002\n"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nwait-pixel 540 1800 #2E7D32 60000\nsleep 1000\nmouse 300 300\nsettle 200\nmouse 400 300\nsettle 200\nmouse 400 300 right\nsettle 200\nmouse 450 320 right\nsettle 200\nmouse 450 320\nsettle 200\nmouse 450 320 middle\nmouse 450 320\nsettle 200\nmouse 540 1500\nsettle 200\nwheel 400 300 -1\nsettle 200\nwheel 400 300 0 2\nsettle 200\npinch 540 400 500 1000 500\nsettle 200\nzoom 540 400 2\nsettle 200\nmouse-leave\nsettle 200\nquit"
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.MouseProbe)
      set_tests_properties(e2e-process-mouse PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      # Drag and drop between views (DragProbe): a finger drags onto a view that takes it, the mouse back onto the source,
      # which takes nothing, then onto a text field. The shadow is seen over that field (the source is blue, the field
      # yellow), then no longer. Then the user drops a file of the PC on the field, which reads it, and another one where
      # nobody takes it.
      aa_e2e(process-drag CODE 0 GOLDEN process-drag.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nwait-pixel 540 1700 #F9A825 60000\nsleep 500\ndrag 540 300 540 1100 400\nsettle 300\nmouse 540 300 left\nsleep 1000\nmouse 540 700 left\nmouse 540 1800 left\nwait-pixel 540 1700 #1565C0 20000\nmouse 540 500 left\nmouse 540 500\nwait-pixel 540 1700 #F9A825 20000\nsettle 300\nmouse 540 300 left\nsleep 1000\nmouse 540 700 left\nmouse 540 1800 left\nmouse 540 1800\nsettle 500\ndrop-file 540 1800 ${CMAKE_CURRENT_SOURCE_DIR}/e2e/data/clipboard/liste d'été.txt\nsleep 1000\nsettle 500\ndrop-file 540 300 ${CMAKE_CURRENT_SOURCE_DIR}/e2e/data/clipboard/image.png\nsettle 500\nquit"
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.DragProbe)
      set_tests_properties(e2e-process-drag PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      # The PC's input method (InputMethodProbe): a text given for good, one composed, its caret, its converted clause, the
      # same given for good then given up, in the order of the keys; the application that changes its text meanwhile; an
      # editor that knows nothing but its input connection; a password; and a view without editor, which gets keys.
      aa_e2e(process-input-method CODE 0 GOLDEN process-input-method.txt
        IGNORE "(processus attaché|application|cycle|activité au)"
        ERROR_MATCH "méthode d'entrée : éditeur, curseur "
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nwait-pixel 540 1700 #F9A825 60000\nsettle 500\ncommit Été \nsettle 400\ncompose に\nsettle 400\ncompose にほ^んご\nsettle 400\ncompose 日[本語]\nsettle 400\ncommit 日本語\nsettle 400\ncompose ab\nsettle 400\ncompose\nsettle 400\ncommit 😀b\nkey DEL\ncommit c\nkey DPAD_LEFT\ncommit d\nsettle 400\ncompose zz\nsettle 400\ncompose w\nsettle 400\ntap 540 700\nsettle 400\ncommit 😀\ncompose か\ncompose 花\ncommit 花\nkey A\nsettle 400\ntap 540 1200\nsettle 400\ncommit été\nsettle 400\ntap 540 1700\nsettle 400\ncompose か\ncommit q😀\nsettle 400\nquit"
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.InputMethodProbe)
      set_tests_properties(e2e-process-input-method PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      # Between two applications (DragBetweenProbe): the file of one may be read by the other, while it keeps the drop.
      aa_e2e(process-drag-between CODE 0 GOLDEN process-drag-between.txt
        IGNORE "(processus attaché|application|cycle|activité au)"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nwait-pixel 540 900 #1565C0 90000\nsleep 500\nmouse 540 900 left\nsleep 1000\nmouse 540 950 left\nwait-pixel 540 300 #2E7D32 30000\nsleep 500\nmouse 540 1000 left\nmouse 540 1200 left\nmouse 540 1200\nsettle 500\nquit"
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.DragBetweenProbe)
      set_tests_properties(e2e-process-drag-between PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      # One clipboard for the device and the PC: a text copied by another program of the PC (`copy`) pasted in a text field,
      # the field's text copied back to the PC, then another text of the PC.
      aa_e2e(process-clipboard-pc CODE 0
        MATCH "clavier : texte « Du PC, à coller »\n.*clavier : texte « x »\n.*clavier : texte « xEncore »\n"
        ERROR_MATCH "presse-papiers du PC : « Du PC, à coller »\n"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nwait-pixel 540 1800 #2E7D32 60000\nsleep 1000\ncopy Du PC, à coller\nkeys CTRL+V\nsettle 200\nkeys CTRL+A\nkeys CTRL+C\nkeys X\nsettle 200\ncopy Encore\nkeys CTRL+V\nsettle 200\nquit"
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.KeyboardProbe)
      set_tests_properties(e2e-process-clipboard-pc PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]"
        ENVIRONMENT "AA_HOST_KEYBOARD=${CMAKE_CURRENT_SOURCE_DIR}/e2e/data/keyboards/french.kcm")
      # The same with a picture then a file of the PC, pasted in a field that takes them, then a picture that another
      # application copies (ClipboardFilesProbe).
      aa_e2e(process-clipboard-files CODE 0
        MATCH "collage : image/png : image.png, [0-9]+ octets, image de 4x3, premier pixel #80ff0000, type du fournisseur image/png, écriture SecurityException\ncollage : text/plain : liste d'été.txt, 14 octets, « pain, fromage », type du fournisseur text/plain, écriture SecurityException\n"
        ERROR_MATCH "presse-papiers du PC : image PNG de 5x2\n"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nwait-pixel 540 1800 #2E7D32 60000\ncopy-image ${CMAKE_CURRENT_SOURCE_DIR}/e2e/data/clipboard/image.png\nkeys CTRL+V\nwait-pixel 540 1800 #1565C0 30000\ncopy-file ${CMAKE_CURRENT_SOURCE_DIR}/e2e/data/clipboard/liste d'été.txt\nkeys CTRL+V\nwait-pixel 540 1800 #6A1B9A 30000\nwait-copy 60000\nquit"
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.ClipboardFilesProbe)
      set_tests_properties(e2e-process-clipboard-files PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]"
        ENVIRONMENT "AA_HOST_KEYBOARD=${CMAKE_CURRENT_SOURCE_DIR}/e2e/data/keyboards/french.kcm")
      # G5: the operation of a runtime permission (AppOpsProbe): the camera's follows the permission granted and
      # revoked, is allowed in front only, five seconds after the application has left; its watcher is told.
      aa_e2e(process-app-ops CODE 0 GOLDEN process-app-ops.txt UNORDERED "(cycle : |activité au|tâche passée)"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.AppOpsProbe)
      # The microphone (RecordProbe), a sine of 1000 Hz at half scale in place of the host's: AudioRecord records it in
      # three formats, tells its positions; no recorder without the permission; silence when it is muted, and five
      # seconds after the application has left the screen, unless a foreground service of type microphone keeps it;
      # AudioManager lists the recording and tells of its changes.
      aa_e2e(process-record CODE 0 GOLDEN process-record.txt UNORDERED "(cycle : |activité au|tâche passée)"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.RecordProbe)
      set_tests_properties(e2e-process-record PROPERTIES ENVIRONMENT "AA_HOST_MICROPHONE=tone 1000")
      # MediaRecorder (MediaRecorderProbe), on the same sine: refused without the permission; its states and exceptions;
      # encoders and a camera that are not there; a voice note with a pause; the limits of duration and size, the file that
      # follows; films drawn on its surface, with sound and without, read back by MediaExtractor and MediaCodec.
      aa_e2e(process-media-recorder CODE 0 GOLDEN process-media-recorder.txt UNORDERED "(cycle : |activité au|tâche passée)"
        IGNORE "com[.]android[.]providers[.]media"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.MediaRecorderProbe)
      # ... a film recorded with its sound, then played by a VideoView in the application's window: its last picture (light
      # blue, yellow / grey, purple) stays, over the colour that the end gives the window.
      aa_e2e(process-media-recorder-window CODE 0
        MATCH "enregistreur : fenêtre : video/avc 128x96 \\+ audio/mp4a-latm\n(.*\n)*enregistreur : fenêtre : film rejoué, 128x96"
        FRAME 1080x1920 "270,350,#21C0C1" "810,350,#BFC020" "270,750,#808080" "810,750,#C01FC1" "540,1100,#800080"
        ARGS exec --input "after-frames 1\nwait-pixel 540 1100 #800080 120000\nsettle 300\nquit" --bootclasspath ${AA_LIBCORE_DIR}
             --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe "aa.host.MediaRecorderProbe$Window")
      set_tests_properties(e2e-process-media-recorder e2e-process-media-recorder-window PROPERTIES
        ENVIRONMENT "AA_HOST_MICROPHONE=tone 1000" SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      # ... with the settings it has by default, AMR NB in 3GPP, then in .amr files with a limit of duration and one of
      # size; MediaPlayer plays each to its end; AMR WB has no encoder. Media Foundation is not involved: never skipped.
      aa_e2e(process-media-recorder-amr CODE 0 GOLDEN process-media-recorder-amr.txt UNORDERED "(cycle : |activité au|tâche passée)"
        IGNORE "com[.]android[.]providers[.]media"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe "aa.host.AmrProbe$Recorder")
      set_tests_properties(e2e-process-media-recorder-amr PROPERTIES ENVIRONMENT "AA_HOST_MICROPHONE=tone 1000")
      # G5: the location, on a device at the Eiffel Tower (AA_HOST_LOCATION, never the PC's own). The arithmetic first: the
      # approximate location, the intervals, the distances, what a client is served. Then LocationManager in an application:
      # without a permission, approximate, precise; the limits of the updates, a pending intent, a client that dies, the
      # user's switch, the permission taken back while it listens.
      aa_e2e(host-location CODE 0 GOLDEN host-location.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.services.LocationRulesProbe)
      aa_e2e(process-location CODE 0 GOLDEN process-location.txt UNORDERED "(cycle : |activité au|tâche passée)"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.LocationProbe)
      set_tests_properties(e2e-process-location PROPERTIES ENVIRONMENT "AA_HOST_LOCATION=48.8584,2.2945,5,35")
      # ... behind another screen: nothing after five seconds, unless a foreground service of type location or
      # ACCESS_BACKGROUND_LOCATION; then every thirty minutes at most.
      aa_e2e(process-location-background CODE 0 GOLDEN process-location-background.txt UNORDERED "(cycle : |activité au|tâche passée)"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.LocationBackgroundProbe)
      set_tests_properties(e2e-process-location-background PROPERTIES ENVIRONMENT "AA_HOST_LOCATION=48.8584,2.2945,5,35")
      # ... on a journey that Windows ends by a refusal, and refused from the start.
      aa_e2e(process-location-access CODE 0 GOLDEN process-location-access.txt UNORDERED "(cycle : |activité au|tâche passée)"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.LocationAccessProbe)
      set_tests_properties(e2e-process-location-access PROPERTIES ENVIRONMENT "AA_HOST_LOCATION=48.8584,2.2945,5,35 20:48.8606,2.3376,5 deny=18000")
      aa_e2e(process-location-denied CODE 0 GOLDEN process-location-denied.txt UNORDERED "(cycle : |activité au|tâche passée)"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.LocationAccessProbe)
      set_tests_properties(e2e-process-location-denied PROPERTIES ENVIRONMENT "AA_HOST_LOCATION=denied")
      # ... the test providers, on a device without a source.
      aa_e2e(process-location-mock CODE 0 GOLDEN process-location-mock.txt UNORDERED "(cycle : |activité au|tâche passée)"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.LocationMockProbe)
      set_tests_properties(e2e-process-location-mock PROPERTIES ENVIRONMENT "AA_HOST_LOCATION=none")
      # G5: the sensors, always made up (AA_HOST_SENSORS, never the PC's own): SensorManager with an accelerometer and a light
      # that changes, at 200 Hz at most, silent behind the home screen; then on a device without any.
      aa_e2e(process-sensors CODE 0 GOLDEN process-sensors.txt UNORDERED "(cycle : |activité au|tâche passée)"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.SensorsProbe)
      set_tests_properties(e2e-process-sensors PROPERTIES ENVIRONMENT "AA_HOST_SENSORS=accelerometer=0.5,0,9.75 light=250@1500:40")
      aa_e2e(process-sensors-none CODE 0 GOLDEN process-sensors-none.txt UNORDERED "(cycle : |activité au|tâche passée)"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.SensorsProbe)
      # G5: a text read aloud, by voices always made up (AA_HOST_VOICES, never the PC's own) and without a sound
      # (--audio-summary, which the engine's process has too): the engine, its languages and its voices, the queues, a stop, a
      # file; on a PC without voices; then for an application that does not say it looks for engines (<queries>).
      foreach(speech process-speech process-speech-none)
        aa_e2e(${speech} CODE 0 GOLDEN ${speech}.txt UNORDERED "(cycle : Main|activité au|tâche passée)"
          IGNORE "cycle : CheckVoices"  # the engine's own process: at its own moment
          ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX} --audio-summary
               ${S}/speech-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.speech --probe aa.host.SpeechProbe)
      endforeach()
      aa_e2e(process-speech-hidden CODE 0 GOLDEN process-speech-hidden.txt UNORDERED "(cycle : |activité au|tâche passée)"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX} --audio-summary
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.SpeechProbe)
      set_tests_properties(e2e-process-speech e2e-process-speech-hidden PROPERTIES
        ENVIRONMENT "AA_HOST_VOICES=fr-FR:Essai en-US:Test@20000")
      # G5: to print, by the image's own dialog (PrintSpooler, whose renderer is a third process) and the print service of the host
      # (apps/print) on simulated printers. A document of two pages that the application wants lying, in grey, on both sides.
      # The dialog opens on "Save as PDF", which has neither grey nor two sides, then the printer chosen in its list is asked
      # what it can do. After a restart it is the one the dialog opens on, and the application has what it wants. Cancelled: the
      # application hears of it. The colours waited for: the first page, the list down to "All printers", the button "Print".
      set(to_print exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX})
      set(printing ${S}/basic-activity.apk aa.host.ProcessLauncher com.anyandroid.samples.basic --probe aa.host.PrintProbe)
      set(printed "page 1 : #FFFFFF au coin, #0000FF en haut, #0000FF en bas.*page 2 : #FFFFFF au coin, #009900 en haut, #009900 en bas")
      aa_e2e(process-print CODE 0 REJECT "plantage : "
        MATCH "imprimante Bureau : ${printed}.*« Essai », 2 page.s., A4 couché, 1119 x 776 points, couleur, 1 exemplaire.*impression : terminé"
        ARGS ${to_print} --input "after-frames 1\nwait-pixel 540 700 #0000FF 240000\ntap 350 75\nwait-pixel 540 480 #F1F0F6 120000\nsleep 1000\ntap 280 75\nwait-pixel 745 1837 #F1F0F6 60000\nsleep 1000\nwait-pixel 922 1800 #4C5E8B 60000\ntap 922 1837\nsleep 240000\nquit"
             ${printing})
      aa_e2e(process-print-again CODE 0 REJECT "plantage : " DATA_OF process-print
        MATCH "imprimante Bureau : ${printed}.*« Essai », 2 page.s., A4 couché, 1119 x 776 points, gris, recto verso, 1 exemplaire.*impression : terminé"
        ARGS ${to_print} --input "after-frames 1\nwait-pixel 540 700 #121212 240000\nwait-pixel 922 1800 #4C5E8B 60000\nsleep 1000\ntap 922 1837\nsleep 240000\nquit"
             ${printing})
      aa_e2e(process-print-cancelled CODE 0 MATCH "impression : fin.*impression : annulé" REJECT "plantage : |imprimante "
        ARGS ${to_print} --input "after-frames 1\nwait-pixel 540 700 #0000FF 240000\nsleep 1000\ntap 424 1837\nsleep 240000\nquit"
             ${printing})
      set_tests_properties(e2e-process-print PROPERTIES FIXTURES_SETUP printed-once)
      set_tests_properties(e2e-process-print-again PROPERTIES FIXTURES_REQUIRED printed-once)
      set_tests_properties(e2e-process-print e2e-process-print-again e2e-process-print-cancelled PROPERTIES
        ENVIRONMENT "AA_HOST_PRINTERS=Bureau Couloir:gray")
      # "Save as PDF" on a PC without printers: the dialog, then the image's file picker (DocumentsUI, on the Downloads of
      # DownloadProvider), which makes the file. The colours: the list ("Add printer"), the button, "New folder" of the picker.
      aa_e2e(process-print-pdf CODE 0 MATCH "impression : terminé" REJECT "plantage : "
        ARGS ${to_print} --input "after-frames 1\nwait-pixel 540 700 #0000FF 240000\ntap 350 75\nwait-pixel 197 184 #30323A 60000\nsleep 1000\ntap 280 75\nsleep 1500\nwait-pixel 922 1800 #4C5E8B 60000\ntap 860 1837\nwait-pixel 890 82 #5D5F68 240000\nsleep 2000\ntap 927 1857\nsleep 240000\nquit"
             ${printing})
      set_tests_properties(e2e-process-print-pdf PROPERTIES FIXTURES_SETUP printed-pdf)
      # G5: speech recognized, by recognizers always made up (AA_HOST_RECOGNIZERS, never the PC's own) that listen to a sine of
      # 1000 Hz in place of the microphone: the recognizer and its languages, a dictation step by step, a stop, a cancellation,
      # two at once, each error, a sound the application gives, the activity of ACTION_RECOGNIZE_SPEECH; on a PC without
      # recognizers; for an application that does not say it looks for them (<queries>); then in silence.
      foreach(recognition process-recognition process-recognition-none)
        aa_e2e(${recognition} CODE 0 GOLDEN ${recognition}.txt UNORDERED "(cycle : Main|activité au|tâche passée)"
          IGNORE "cycle : Recognize"  # the recognizer's own process: at its own moment
          ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${S}/recognition-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.recognition --probe aa.host.RecognitionProbe)
      endforeach()
      aa_e2e(process-recognition-hidden CODE 0 GOLDEN process-recognition-hidden.txt UNORDERED "(cycle : |activité au|tâche passée)"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.RecognitionProbe)
      aa_e2e(process-recognition-silence CODE 0 GOLDEN process-recognition-silence.txt UNORDERED "(cycle : |activité au|tâche passée)"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/recognition-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.recognition --probe "aa.host.RecognitionProbe$Silence")
      # The screen of ACTION_RECOGNIZE_SPEECH on a sentence that is not understood: tried again, cancelled (the application gets
      # RESULT_NO_MATCH), then asked for without a title. Its dialog is shown in onCreate, before the activity's own window.
      aa_e2e(process-recognition-screen CODE 0 MATCH "dictée : écran : code 1, null"
        FRAME 1080x1920 "540,400,#5F5F62" "540,1010,#EDEDF6" "664,819,#30323A" "627,1120,#EDEDF6" "770,1080,#4B5D8B"
        ARGS exec --input "after-frames 1\nwait-pixel 770 1080 #4B5D8B 90000\nsettle 300\ntap 855 1091\nwait-pixel 770 1080 #EDEDF6 60000\nwait-pixel 770 1080 #4B5D8B 60000\nsettle 300\ntap 627 1091\nwait-pixel 664 819 #30323A 60000\nwait-pixel 770 1080 #4B5D8B 60000\nsettle 300\nquit"
             --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/recognition-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.recognition --probe "aa.host.RecognitionProbe$Screen")
      set_tests_properties(e2e-process-recognition e2e-process-recognition-hidden e2e-process-recognition-screen PROPERTIES
        ENVIRONMENT "AA_HOST_RECOGNIZERS=fr-FR:bonjour le monde|bonjour tout le monde|bonsoir,en-US:,de-DE:!;AA_HOST_MICROPHONE=tone 1000")
      set_tests_properties(e2e-process-recognition-silence PROPERTIES
        ENVIRONMENT "AA_HOST_RECOGNIZERS=fr-FR:bonjour le monde;AA_HOST_MICROPHONE=tone 0")
      # G5: BiometricPrompt and the screen lock credential, by answers always made up (AA_HOST_HELLO, never Windows Hello itself):
      # what the device says it has and each end of a request; the same where Windows Hello is not set up; a request taken back
      # by the application, replaced by another, of an application that dies, then goes behind; the activity of KeyguardManager,
      # which Settings does not answer; keys that need the person, for a time or at each use. No success but for an "ok".
      set(asks exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${S}/hello-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.vault --probe)
      aa_e2e(process-hello CODE 0 GOLDEN process-hello.txt UNORDERED "(cycle : |activité au|tâche passée)"
        ERROR_MATCH "Windows Hello simulé : « Coffre.Un.Sous-titre.Description »" ARGS ${asks} aa.host.HelloProbe)
      aa_e2e(process-hello-none CODE 0 GOLDEN process-hello-none.txt UNORDERED "(cycle : |activité au|tâche passée)"
        ARGS ${asks} "aa.host.HelloProbe$None")
      aa_e2e(process-hello-interrupted CODE 0 GOLDEN process-hello-interrupted.txt
        UNORDERED "(cycle : |activité au|tâche passée)" IGNORE "(processus attaché|application) : "  # of the one that dies
        ARGS ${asks} "aa.host.HelloProbe$Interrupted")
      aa_e2e(process-hello-confirm CODE 0 GOLDEN process-hello-confirm.txt UNORDERED "(cycle : Main|activité au|tâche passée)"
        IGNORE "cycle : Confirm"  # its own process: at its own moment
        ERROR_MATCH "« Windows Hello.Ouvrir le coffre.Coffre.Pour voir les notes »" ARGS ${asks} "aa.host.HelloProbe$Confirmation")
      aa_e2e(process-hello-keys CODE 0 GOLDEN process-hello-keys.txt UNORDERED "(cycle : |activité au|tâche passée)"
        ARGS ${asks} "aa.host.HelloProbe$Keys")
      aa_e2e(process-hello-typed-refused CODE 0 REJECT "accepté|refusé|échec|sans réponse|choisi : true"
        MATCH "code : genre SecurityException\nhello : un code, vérifié : SecurityException.*hello : rien, choisi : SecurityException\nhello : poignée : SecurityException\nhello : après : genre SecurityException, dernière fois -1"
        ARGS ${asks} "aa.host.HelloProbe$Typed")
      set_tests_properties(e2e-process-hello-typed-refused PROPERTIES ENVIRONMENT "AA_HOST_HELLO=ok,ok,ok,ok")
      set_tests_properties(e2e-process-hello PROPERTIES ENVIRONMENT "AA_HOST_HELLO=ok,refus,ok,annule,epuise,occupe")
      set_tests_properties(e2e-process-hello-interrupted PROPERTIES
        ENVIRONMENT "AA_HOST_HELLO=ok@60000,ok@60000,ok,ok@60000,ok,ok@60000,ok")
      set_tests_properties(e2e-process-hello-confirm PROPERTIES ENVIRONMENT "AA_HOST_HELLO=ok,annule,refus,annule")
      set_tests_properties(e2e-process-hello-keys PROPERTIES ENVIRONMENT "AA_HOST_HELLO=ok,refus,ok")
      # G5: to share, by the image's own sheet (IntentResolver). A text; an application installed while the sheet is open comes into
      # its list, is chosen and given the text; then a picture of a provider that is not exported, which the sheet shows and the
      # one chosen reads, that picture only. An application hears who gave it a Uri, not who gave it a text (<queries>). The
      # colours: the icon of Messaging, second in the list once the new one is there; the picture.
      set(to_share exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX})
      set(sharing ${S}/share-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.share --probe)
      set(chosen "choisie com.anyandroid.samples.share.target")
      aa_e2e(process-share CODE 0 REJECT "plantage : "
        MATCH "partage : text/plain.*reçu : text/plain, « Un texte à partager », de null, la feuille effacée.*partage : image/png, ${chosen}.*reçu : image/png, image 300 x 200 juste, de android-app://com.anyandroid.samples.share, la feuille effacée.*reçu : une autre image refusée : SecurityException.*partage : fini, ${chosen}"
        ARGS ${to_share} --push ${S}/share-target.apk=/sdcard/share-target.apk
             --input "after-frames 1\nwait-pixel 316 1740 #91C653 120000\nsleep 1000\ntap 107 1730\nwait-pixel 300 900 #CC0000 120000\nwait-pixel 316 1740 #91C653 60000\nsleep 1000\ntap 107 1730\nsleep 120000\nquit"
             ${sharing} aa.host.ShareProbe)
      # One application only takes a text: it is opened at once, here the image's Messaging and its choice of a conversation.
      aa_e2e(process-share-only CODE 0 MATCH "ShareIntentActivity.onResume" REJECT "plantage : |ChooserActivityLauncher.onResume"
        FRAME 1080x1920 "540,640,#FFFFFF" "336,790,#D4D4D4" "540,1500,#262627"
        ARGS ${to_share} --input "after-frames 1\nwait-pixel 336 790 #D4D4D4 120000\nsettle 500\nquit" ${sharing} "aa.host.ShareProbe$Only")
      # Two applications, each with a job 0 (WorkManager numbers them so): neither sees, replaces nor cancels the other's.
      aa_e2e(process-job-uids CODE 0 REJECT "plantage : "
        MATCH "tâches de com.anyandroid.samples.share : 0 com.anyandroid.samples.share/.Job\n.*tâches de com.anyandroid.samples.share.target : aucune\n.*tâches de com.anyandroid.samples.share.target : 0 com.anyandroid.samples.share.target/.Job\n.*tâches de com.anyandroid.samples.share.target : aucune\n.*tâches de com.anyandroid.samples.share : 0 com.anyandroid.samples.share/.Job\n"
        ARGS ${to_share} --push ${S}/share-target.apk=/sdcard/share-target.apk ${sharing} aa.host.JobUidProbe)
      # "Open with", the platform's ResolverActivity in its own process (system:ui), between the image's Gallery and an application
      # just installed: "Just once", then the last one chosen is offered first, "Always", then nothing is asked; the device
      # restarted, still nothing, until a third application opens pictures; "Always" among the three stands once that one is gone.
      # The colour: the icon of Gallery, where each screen has it.
      set(asked "ouvrir : android/com.android.internal.app.ResolverActivity")
      set(direct "ouvrir : com.anyandroid.samples.share.target/.ReceiveActivity")
      set(opened "reçu : image/png, image 300 x 200 juste, de android-app://com.anyandroid.samples.share, la feuille effacée.*reçu : une autre image refusée : SecurityException")
      aa_e2e(process-open-with CODE 0 REJECT "plantage : "
        MATCH "${asked}.*${opened}.*${asked}.*${opened}.*${direct}.*${opened}.*${direct}.*ouvrir : fini"
        ARGS ${to_share} --push ${S}/share-target.apk=/sdcard/share-target.apk
             --input "after-frames 1\nwait-pixel 90 1632 #4C8BF4 120000\nsleep 1000\ntap 400 1512\nsleep 1000\ntap 740 1830\nwait-pixel 90 1816 #4C8BF4 60000\nsleep 1000\ntap 943 1508\nsleep 120000\nquit"
             ${sharing} aa.host.OpenProbe)
      set_tests_properties(e2e-process-open-with PROPERTIES FIXTURES_SETUP open-with)
      aa_e2e(process-open-with-again CODE 0 DATA_OF process-open-with REJECT "plantage : "
        MATCH "${direct}.*${opened}.*${asked}.*${opened}.*${direct}.*ouvrir : fini"
        ARGS ${to_share} --input "after-frames 1\nwait-pixel 90 1668 #4C8BF4 120000\nsleep 1000\ntap 943 1360\nsleep 120000\nquit"
             ${sharing} "aa.host.OpenProbe$Again")
      set_tests_properties(e2e-process-open-with-again PROPERTIES FIXTURES_REQUIRED open-with)
      # The same picture opened with the image's Gallery, drawn with OpenGL in its own process: its two halves, its title bar.
      aa_e2e(process-open-with-gallery CODE 0 REJECT "plantage : " MATCH "${asked}.*processus attaché : com.android.gallery3d"
        FRAME 1080x1920 "270,960,#CC0000" "810,960,#0000CC" "540,400,#1A1A1A" "540,1500,#1A1A1A" "1006,62,#838383" "54,44,#F6F6F6"
        ARGS ${to_share} --push ${S}/share-target.apk=/sdcard/share-target.apk
             --input "after-frames 1\nwait-pixel 90 1632 #4C8BF4 120000\nsleep 1000\ntap 400 1660\nsleep 1000\ntap 740 1830\nwait-pixel 270 960 #CC0000 120000\nsettle 2000\nquit"
             ${sharing} aa.host.OpenProbe)
      # No vibrator: none is announced, to vibrate has no effect; refused, as on a phone, without the permission VIBRATE.
      aa_e2e(process-vibrator CODE 0 GOLDEN process-vibrator.txt UNORDERED "(cycle : |activité au|tâche passée)"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.VibratorProbe)
      aa_e2e(process-vibrator-refused CODE 0 GOLDEN process-vibrator-refused.txt UNORDERED "(cycle : |activité au|tâche passée)"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/basic-activity.apk aa.host.ProcessLauncher com.anyandroid.samples.basic --probe aa.host.VibratorProbe)
      # G5: the camera, always one made up (AA_HOST_CAMERA, never the PC's webcam). CameraManager on a device without one.
      aa_e2e(process-camera-none CODE 0 GOLDEN process-camera-none.txt UNORDERED "(cycle : |activité au|tâche passée)"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.CameraProbe)
      # ... with one: what it says of itself, its missing lamp; refused without the permission and behind another screen.
      aa_e2e(process-camera-service CODE 0 GOLDEN process-camera-service.txt UNORDERED "(cycle : |activité au|tâche passée)"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.CameraProbe)
      # Camera2 on a pattern of four colours (CameraCaptureProbe): a preview to a YUV reader and a texture, each image with its
      # result; a photograph, its Exif and thumbnail read back; a burst and the zoom; what is refused; a reader closed.
      aa_e2e(process-camera-capture CODE 0 GOLDEN process-camera-capture.txt UNORDERED "(cycle : |activité au|tâche passée)"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.CameraCaptureProbe)
      set_tests_properties(e2e-process-camera-service e2e-process-camera-capture PROPERTIES
        ENVIRONMENT "AA_HOST_CAMERA=pattern back 1280x720")
      # ... a SurfaceView over the activity: the pattern upright, though the sensor is on its side; mirrored for a front camera.
      foreach(side back front)
        set(corners "270,500,#FE0000" "810,500,#00FF01" "270,1500,#0000FF" "810,1500,#FFFF00")
        set(first "#FE0000")
        if(side STREQUAL front)
          set(corners "270,500,#00FF01" "810,500,#FE0000" "270,1500,#FFFF00" "810,1500,#0000FF")
          set(first "#00FF01")
        endif()
        aa_e2e(process-camera-window-${side} CODE 0 MATCH "caméra : aperçu dans la fenêtre"
          FRAME 1080x1920 "540,28,#1A1B20" ${corners} "540,1000,#FFFFFF" "320,1000,#FFFFFF" "760,1000,#FFFFFF"
          ARGS exec --input "after-frames 1\nwait-pixel 270 500 ${first} 120000\nquit" --bootclasspath ${AA_LIBCORE_DIR}
               --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.CameraWindowProbe)
        set_tests_properties(e2e-process-camera-window-${side} PROPERTIES ENVIRONMENT "AA_HOST_CAMERA=pattern ${side} 1280x720")
      endforeach()
      aa_e2e(process-camera-window-landscape CODE 0 MATCH "caméra : aperçu dans la fenêtre"
        FRAME 1920x1080 "480,300,#FE0000" "1440,300,#00FF01" "480,1000,#0000FF" "1440,1000,#FFFF00" "960,600,#FFFFFF"
        ARGS exec --input "after-frames 1\nwait-pixel 480 300 #FE0000 120000\nquit" --bootclasspath ${AA_LIBCORE_DIR}
             --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe "aa.host.CameraWindowProbe$Landscape")
      set_tests_properties(e2e-process-camera-window-landscape PROPERTIES ENVIRONMENT "AA_HOST_CAMERA=pattern back 1280x720")
      # ... a camera lost while it is open (CameraLossProbe): unplugged, taken by another program, refused by Windows; the
      # application that leaves the screen, whose permission is taken back.
      foreach(how unplugged busy denied access)
        set(probe aa.host.CameraLossProbe)
        set(is_unplugged "unplug=1500")
        set(is_busy "busy=1")
        set(is_denied "deny")
        set(is_access "")
        if(how STREQUAL access)
          set(probe "aa.host.CameraLossProbe$Access")
        endif()
        aa_e2e(process-camera-${how} CODE 0 GOLDEN process-camera-${how}.txt UNORDERED "(cycle : |activité au|tâche passée)"
          ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe ${probe})
        set_tests_properties(e2e-process-camera-${how} PROPERTIES ENVIRONMENT "AA_HOST_CAMERA=pattern ${is_${how}}")
      endforeach()
      # ... two applications (CameraPairProbe): camera-demo, installed and started by the first one, takes the camera from it,
      # keeps it from behind, and gives it back by the death of its process.
      aa_e2e(process-camera-two-apps CODE 0
        MATCH "caméra : la première : ouverte 0, image true\n(.*\n)*caméra : la seconde vient devant : déconnectée\n(.*\n)*caméra : la première : fermée\n(.*\n)*caméra : la caméra : prise\n(.*\n)*caméra : de derrière : refusée, erreur\n(.*\n)*caméra : la seconde est tuée, la caméra : disponible\n(.*\n)*caméra : la première, revenue : ouverte 0, image true"
        ARGS exec --push ${S}/camera-demo.apk=/sdcard/install-me.apk
             --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/installer-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.installer --probe aa.host.CameraPairProbe)
      set_tests_properties(e2e-process-camera-two-apps PROPERTIES ENVIRONMENT "AA_HOST_CAMERA=pattern")
      # ... an application as any other (camera-demo): the dialog of the permission, the preview in the upper half, a tap for a
      # photograph in the lower one, on its side (its JPEG as the sensor sees it, 640x480 in a view of 1080x887). Three taps:
      # the window of the dialog, no longer seen but not yet removed, may still take the first one.
      aa_e2e(process-camera-demo CODE 0 MATCH "appareil photo : aperçu\n(.*\n)*appareil photo : photo"
        FRAME 1080x1920 "540,28,#1A1B20" "270,300,#FE0000" "810,300,#00FF01" "270,900,#0000FF" "810,900,#FFFF00"
          "270,1150,#00FF01" "810,1150,#FFFF00" "270,1800,#FE0000" "810,1800,#0000FE"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nwait-pixel 200 992 #4C5E8B 60000\nsettle 1000\ntap 540 992\nwait-pixel 270 900 #0000FF 60000\ntap 540 590\nsleep 1000\ntap 540 590\nsleep 1000\ntap 540 590\nwait-pixel 270 1800 #FE0000 60000\nquit"
             ${S}/camera-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.camera)
      set_tests_properties(e2e-process-camera-demo PROPERTIES ENVIRONMENT "AA_HOST_CAMERA=pattern back 1280x720")
      # The old Camera on the same pattern (LegacyCameraProbe): its parameters and those it refuses, the pictures of
      # PreviewCallback, a photograph, what is refused out of turn; unplugged; its preview in a window.
      aa_e2e(process-camera-legacy CODE 0 GOLDEN process-camera-legacy.txt UNORDERED "(cycle : |activité au|tâche passée)"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.LegacyCameraProbe)
      set_tests_properties(e2e-process-camera-legacy PROPERTIES ENVIRONMENT "AA_HOST_CAMERA=pattern back 1280x720")
      aa_e2e(process-camera-legacy-unplugged CODE 0
        MATCH "caméra : débranchée : erreur 2, photo : RuntimeException \\(takePicture failed\\)\ncaméra : après : 0 caméra, RuntimeException \\(Fail to connect to camera service\\)"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe "aa.host.LegacyCameraProbe$Loss")
      set_tests_properties(e2e-process-camera-legacy-unplugged PROPERTIES ENVIRONMENT "AA_HOST_CAMERA=pattern unplug=1500")
      foreach(side back front)
        set(corners "270,500,#FE0000" "810,500,#00FF01" "270,1500,#0000FF" "810,1500,#FFFF00")
        set(first "#FE0000")
        if(side STREQUAL front)
          set(corners "270,500,#00FF01" "810,500,#FE0000" "270,1500,#FFFF00" "810,1500,#0000FF")
          set(first "#00FF01")
        endif()
        aa_e2e(process-camera-legacy-window-${side} CODE 0 MATCH "caméra : ancienne : aperçu dans la fenêtre"
          FRAME 1080x1920 "540,28,#1A1B20" ${corners} "540,1000,#FFFFFF"
          ARGS exec --input "after-frames 1\nwait-pixel 270 500 ${first} 120000\nquit" --bootclasspath ${AA_LIBCORE_DIR}
               --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe "aa.host.LegacyCameraProbe$Window")
        set_tests_properties(e2e-process-camera-legacy-window-${side} PROPERTIES
          ENVIRONMENT "AA_HOST_CAMERA=pattern ${side} 1280x720")
      endforeach()
      # ... filmed by MediaRecorder (CameraFilmProbe), with a sine: the application's camera and a CamcorderProfile, the
      # recorder's own, fast motion, Camera2; each film read back.
      aa_e2e(process-camera-film CODE 0 GOLDEN process-camera-film.txt UNORDERED "(cycle : |activité au|tâche passée)"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.CameraFilmProbe)
      set_tests_properties(e2e-process-camera-film PROPERTIES ENVIRONMENT
        "AA_HOST_CAMERA=pattern back 1280x720;AA_HOST_MICROPHONE=tone 1000")
      # libcamera2ndk (samples/native-camera, NativeCameraProbe): refused without the permission; what the camera is; a
      # preview in an AImageReader and a photograph in another, the order of the callbacks, what is refused, the end of a
      # session and of a device, the listener of the manager; then the preview in the window of the activity.
      set(camera_abis native-camera)
      if(AA_ARM64)
        list(APPEND camera_abis native-camera-arm64)
      endif()
      foreach(apk ${camera_abis})
        aa_e2e(process-${apk} CODE 0 MATCH "activité au premier plan(.*\n)*caméra : permission donnée"
          ERROR_MATCH "I/native-camera: liste : 0, 1 caméra, « 0 ».*I/native-camera: inconnue : -10001.*I/native-camera: caméra 0 : face 1, capteur 90, tailles JPEG 1, BLOB 0, nom 1, absente -10004.*I/native-camera: sans la permission : -10013.*I/native-camera: avec elle : 0.*I/native-camera: prise : rappels [+]?-[\r\n].*I/native-camera: session : 0, 0 ; sortie non configurée : -10001.*I/native-camera: autre session : 0 ; la première : -10007, suite -1, rappels F.*I/native-camera: aperçu : 3 plans : 150,44,21 226,1,149 76,85,255 29,255,107 255,128,128.*I/native-camera: réglages : 0, -10001, -10001 ; photo : 0, 0, rappels scq, contexte 1, orientation 90, même instant 1, 1 plan, 1280x720.*I/native-camera: arrêt : 0, suite finie 1, prête 1, autre 0.*I/native-camera: session fermée : rappels F.*I/native-camera: sortie partagée : 0, 0, 0, 0 ; la sienne 1, l'autre 0.*I/native-camera: rendue : 0, rappels [+].*I/native-camera: dans la fenêtre : 0"
          FRAME 1080x1920 "270,500,#FE0000" "810,500,#00FF01" "270,1500,#0000FF" "810,1500,#FFFF00" "540,1000,#FFFFFF"
          ARGS exec --input "after-frames 1\nwait-pixel 270 500 #FE0000 120000\nquit" --bootclasspath ${AA_LIBCORE_DIR}
               --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${S}/${apk}.apk aa.host.ProcessLauncher com.anyandroid.samples.nativecamera --probe aa.host.NativeCameraProbe)
        set_tests_properties(e2e-process-${apk} PROPERTIES ENVIRONMENT "AA_HOST_CAMERA=pattern back 1280x720")
      endforeach()
      # The routes and the players of the sound (MediaRouterProbe): MediaRouter and MediaRouter2 find the
      # speaker, the one route of the device ("media_router", as MediaRouterService.SystemProvider gives it);
      # AudioManager names it for a media stream and for a call, and tells a listener of the player that
      # starts, then stops; no wireless display; another package's name refused.
      aa_e2e(process-media-router CODE 0
        MATCH "routes : volume : fixe false, A2DP false\nroutes : sortie : 48000 Hz, 480 trames, casque false, types \\[2\\]\nroutes : appareils : 1 pour un média, type 2, 1 pour un appel, sonnerie 2, enregistrements 0\nroutes : lecture : avant false 0, pendant true 1, usage 1, après false 0, prévenue true true\nroutes : affichage sans fil : état de la fonction 0, 0 écran\nroutes : MediaRouter : 1 route, « Phone », types 3, locale true, volume 5/15\nroutes : sélectionnée : true\nroutes : MediaRouter2 : session « com.android.server.media/.SystemMediaRoute2Provider:SYSTEM_SESSION », 1 route, « Phone », com.android.server.media/.SystemMediaRoute2Provider:DEFAULT_ROUTE, système true, type 2, volume 5/15, \\[android.media.route.feature.LIVE_AUDIO, android.media.route.feature.LIVE_VIDEO, android.media.route.feature.LOCAL_PLAYBACK\\]\nroutes : paquet d'autrui : refusé \\(callerPackageName does not match calling uid.\\)\nroutes : micro : tampon 3840, -2 sans format, état 0, démarrage refusé, lecture -3"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.MediaRouterProbe)
      # G5: a media session, its controllers and the media keys (MediaSessionService).
      aa_e2e(process-media-session CODE 0
        MATCH "média : propres sessions : 0 active\nmédia : celles de tous : refusées \\(Missing permission to control media.\\)\nmédia : session : prévenue de 1, « sonde » de com.anyandroid.samples.platform, la même true\nmédia : titre : titre Morceau, lu Morceau\nmédia : état : état 3, lu 3 à 30100\nmédia : file : file 50, lu 50, dernier m49, puis file vide\nmédia : ordres : lecture, position 1234, morceau 12, action aimer 7, événement bonjour\nmédia : volume : type 1, 5/15\nmédia : touches : lecture, pause\nmédia : fin : fin, 0 active, état null, touche 126 0, touche 126 1"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.MediaSessionProbe)
      # G5: the volumes (StreamVolumes, AudioModes): what each index does to the samples the process mixes, its
      # broadcasts, the keys, a session, a route, the mode, the ringer; then the same device started again.
      aa_e2e(process-volume CODE 0 GOLDEN process-volume.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.VolumeProbe)
      aa_e2e(process-volume-restart CODE 0 GOLDEN process-volume-restart.txt DATA_OF process-volume
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.VolumeProbe)
      set_tests_properties(e2e-process-volume PROPERTIES FIXTURES_SETUP volume)
      set_tests_properties(e2e-process-volume-restart PROPERTIES FIXTURES_REQUIRED volume)
      # G5: no spatializer, and the loudness parameters of the decoders on the built-in speaker (LoudnessUpdates).
      aa_e2e(process-loudness CODE 0 GOLDEN process-loudness.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.LoudnessProbe)
      set_tests_properties(e2e-process-loudness PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      # G5: the system bars (SystemBars) of a device that has them: the status bar hidden (the application's green
      # reaches the top of the image), then under a dialog, shown again (its background's colour at the top), the
      # navigation bar hidden; the first step alone; and a device without bars, where nothing is to control.
      set(system_bars --push ${E}/data/system_bars=/data/system/system_bars)
      set(bars_ready "after-frames 1\nwait-pixel 540 1000 #2E7D32 60000\nsettle 500")
      aa_e2e(process-system-bars CODE 0 GOLDEN process-system-bars.txt
        FRAME 1080x1920 "540,30,#1A1B20" "540,62,#1A1B20" "540,63,#2E7D32" "540,1000,#2E7D32" "540,1900,#2E7D32"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX} ${system_bars}
             --input "${bars_ready}\nwait-pixel 540 30 #1A1B20 60000\ntap 540 1000\nwait-pixel 540 30 #2E7D32 60000\ntap 540 1000\nsettle 1500\ntap 540 1000\nwait-pixel 540 30 #1A1B20 60000\nsettle 500\ntap 540 1000\nwait-pixel 540 1900 #2E7D32 60000\nsettle 500\nquit"
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.SystemBarsProbe)
      aa_e2e(process-system-bars-hidden CODE 0 MATCH "masquer la barre d'état.*état 0 false, navigation 126 true"
        FRAME 1080x1920 "540,0,#2E7D32" "540,30,#2E7D32" "540,1793,#2E7D32" "540,1794,#000000" "540,1900,#000000"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX} ${system_bars}
             --input "${bars_ready}\ntap 540 1000\nwait-pixel 540 30 #2E7D32 60000\nsettle 500\nquit"
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.SystemBarsProbe)
      aa_e2e(process-system-bars-none CODE 0 MATCH "contrôle : état false, navigation false.*état 0 false, navigation 0 false, en tout 0.0"
        FRAME 1080x1920 "540,0,#2E7D32" "540,1919,#2E7D32"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "${bars_ready}\ntap 540 1000\nsettle 500\nquit"
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.SystemBarsProbe)
      set_tests_properties(e2e-process-system-bars e2e-process-system-bars-hidden e2e-process-system-bars-none
        PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      # J3: local system services ("package" through the framework's PackageParser), and the
      # trace of the framework's calls to them.
      aa_e2e(host-services CODE 0 GOLDEN host-services.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --trace-services ${S}/basic-activity.apk aa.host.ServicesProbe com.anyandroid.samples.basic)
      # J4: direct application launch through the real framework, lifecycle up to onResume.
      aa_e2e(launch CODE 0 GOLDEN launch.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/basic-activity.apk aa.host.Launcher com.anyandroid.samples.basic)
      # J5 and J7: launch by ActivityThread's real handlers, the window's first
      # frame drawn in software (Skia) and written as a PNG. Probes: the action
      # bar and its title, then, below it, the stems of a letter of each
      # TextView, the button and its text, and the window's background.
      aa_e2e(process-launch CODE 0 GOLDEN process-launch.txt
        FRAME 1080x1920 "540,28,#1A1B20" "48,75,#E1E1E2" "6,184,#787A84" "1000,185,#EDEDF6" "135,244,#787A84"
              "300,300,#D6D7D7" "495,332,#30323A" "540,1000,#EDEDF6"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/basic-activity.apk aa.host.ProcessLauncher com.anyandroid.samples.basic --until-resumed)
      # The application's process, prepared while system_server starts, then told who it is (as
      # Zygote's usapMain); with --no-prepared it is started once it is asked for: the same thing
      # seen either way.
      foreach(aa_run "" -off)
        if(aa_run STREQUAL "")
          set(aa_prepared_args --log-level debug)
          set(aa_prepared_match ERROR_MATCH "processus préparé\n.*processus com\\.anyandroid\\.samples\\.basic démarré")
        else()
          set(aa_prepared_args --no-prepared)
          set(aa_prepared_match "")
        endif()
        aa_e2e(process-prepared${aa_run} CODE 0 GOLDEN process-launch.txt ${aa_prepared_match}
          FRAME 1080x1920 "540,28,#1A1B20" "48,75,#E1E1E2" "6,184,#787A84" "1000,185,#EDEDF6" "135,244,#787A84"
                "300,300,#D6D7D7" "495,332,#30323A" "540,1000,#EDEDF6"
          ARGS exec ${aa_prepared_args} --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE}
               --host-dex ${AA_HOST_DEX}
               ${S}/basic-activity.apk aa.host.ProcessLauncher com.anyandroid.samples.basic --until-resumed)
      endforeach()
      # The APEX modules decompressed by a first run (--apex-cache, here empty before it) serve
      # the second: the same frame both times, ART's module inflated then read back.
      foreach(aa_run cold warm)
        if(aa_run STREQUAL "cold")
          set(aa_cache_args ERROR_MATCH "com\\.android\\.art\\.capex en [0-9]+ ms\n")
        else()
          set(aa_cache_args ERROR_MATCH "com\\.android\\.art\\.capex en [0-9]+ ms \\(déjà décompressé\\)"
              DATA_OF process-apex-cache-cold)
        endif()
        aa_e2e(process-apex-cache-${aa_run} CODE 0 GOLDEN process-launch.txt OWN_APEX_CACHE ${aa_cache_args}
          FRAME 1080x1920 "540,28,#1A1B20" "48,75,#E1E1E2" "6,184,#787A84" "1000,185,#EDEDF6" "135,244,#787A84"
                "300,300,#D6D7D7" "495,332,#30323A" "540,1000,#EDEDF6"
          ARGS exec --log-level debug --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE}
               --host-dex ${AA_HOST_DEX}
               ${S}/basic-activity.apk aa.host.ProcessLauncher com.anyandroid.samples.basic --until-resumed)
      endforeach()
      set_tests_properties(e2e-process-apex-cache-cold PROPERTIES FIXTURES_SETUP apex-cache)
      set_tests_properties(e2e-process-apex-cache-warm PROPERTIES FIXTURES_REQUIRED apex-cache)
      # G4 (J6, J7): native-lib's real lib/x86_64/libnative.so, served at its nativeLibraryDir
      # (/data/app/<package>/lib/x86_64) and loaded by System.loadLibrary through the real
      # framework and libcore (BaseDexClassLoader.findLibrary, Runtime.nativeLoad) on the bionic
      # shims. JNI_OnLoad registers add() (RegisterNatives), logs through liblog, and makes a
      # direct ByteBuffer over its own bytes (NewDirectByteBuffer) that Java reads (getInt);
      # stringFromJNI() is bound to its Java_ symbol on its first call, formats with snprintf, and
      # writes then reads back a file of its data directory (the file shims take the GIL back:
      # native code runs without it).
      # JNI_OnLoad also checks AF_UNIX from native code (the libcore's sockets through the shims):
      # a pair, a path name, an abstract name and an autobound sender, a descriptor passed with
      # SCM_RIGHTS, SOCK_SEQPACKET records; "AF_UNIX : 0" when all pass.
      # Probes: the action bar, strokes of the "4" and of the "2" of "42" (add(40, 2)), the
      # background after the text and below it.
      # Other F-Droid applications whose native code exists only for ARM (ADR-013), given as
      # AA_CUTECALC_APK and AA_SQUARECHESS_APK (tools/fetch-android-inputs.sh --arm64-apps):
      # Vanilla, a calculator (Jetpack Compose; 7 × 8 typed, "56" shown), and Square Chess,
      # whose engine is libsquarefish.so: a game against the computer as Black, the engine's
      # first move computed by the translated library and written in the move list.
      set(AA_CUTECALC_APK "" CACHE FILEPATH "Vanilla d'F-Droid (com.sosauce.cutecalc, versionCode 50009), code natif ARM seulement")
      set(AA_SQUARECHESS_APK "" CACHE FILEPATH "Square Chess d'F-Droid (com.dataespresso.squarechess, versionCode 21), moteur ARM seulement")
      if(AA_ARM64 AND AA_CUTECALC_APK AND EXISTS ${AA_CUTECALC_APK})
        aa_e2e(process-cutecalc-arm64 CODE 0 MATCH "cycle : com.sosauce.vanilla.app.MainActivity.onResume"
          FRAME 1080x1920 "897,250,#5B4302" "145,1010,#1B1B1F" "935,1800,#5B4302" "540,600,#FBF8FD"
          ARGS exec --input "after-frames 1\nsettle 4000\ntap 145 1010\nsettle 1500\ntap 935 1010\nsettle 1500\ntap 408 1010\nsettle 1500\ntap 935 1800\nsettle 4000\nquit"
               --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${AA_CUTECALC_APK} aa.host.ProcessLauncher com.sosauce.cutecalc)
      endif()
      if(AA_ARM64 AND AA_SQUARECHESS_APK AND EXISTS ${AA_SQUARECHESS_APK})
        aa_e2e(process-squarechess-arm64 CODE 0 MATCH "cycle : MainActivity.onResume"
          ERROR_MATCH "bibliothèque native chargée : /data/app/com.dataespresso.squarechess/lib/arm64/libsquarefish.so"
          FRAME 1080x1920 "146,1508,#DCC399" "60,1428,#8A9790" "600,1100,#000000" "72,285,#FFFFFF"
          ARGS exec --log-level debug --input "after-frames 1\nsettle 4000\ntap 290 400\nsettle 4000\ntap 715 700\nsettle 1500\ntap 773 1695\nsettle 15000\nquit"
               --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${AA_SQUARECHESS_APK} aa.host.ProcessLauncher com.dataespresso.squarechess)
      endif()
      # CrossWords (org.eehouse.android.xw4, versionCode 204), a word game whose robot player is
      # libxwjni.so in arm64 (AA_CROSSWORDS_APK): a one-device game started with the defaults,
      # the board drawn and the robot's first move announced in a dialog. Its list of changes, shown
      # in onCreate, is closed first. Needs WebView2.
      set(AA_CROSSWORDS_APK "" CACHE FILEPATH "CrossWords d'F-Droid (org.eehouse.android.xw4, versionCode 204), moteur ARM seulement")
      if(AA_ARM64 AND AA_WEBVIEW2_LOADER AND AA_CROSSWORDS_APK AND EXISTS ${AA_CROSSWORDS_APK})
        aa_e2e(process-crosswords-arm64 CODE 0 MATCH "cycle : MainActivity.onResume"
          ERROR_MATCH "bibliothèque native chargée : /data/app/org.eehouse.android.xw4/lib/arm64/libxwjni.so"
          FRAME 1080x1920 "90,390,#1C001C" "380,390,#001C1C" "540,1000,#424242" "60,1700,#292918"
          ARGS exec --log-level debug --input "after-frames 1\nsettle 6000\ntap 894 1797\nsettle 2000\ntap 540 1730\nsettle 4000\ntap 300 888\nsettle 2000\ntap 835 1270\nsettle 15000\nquit"
               --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${AA_CROSSWORDS_APK} aa.host.ProcessLauncher org.eehouse.android.xw4)
        set_tests_properties(e2e-process-crosswords-arm64 PROPERTIES ENVIRONMENT "AA_WEBVIEW2_LOADER=${AA_WEBVIEW2_LOADER}")
      endif()
      # GoDroid (com.samthegliderpilot.godroid, versionCode 23, AA_GODROID_APK): its board is a
      # JPEG texture in a SurfaceView, and its opponent is GnuGo, an arm64 executable of its lib
      # directory started by ProcessBuilder and spoken to in GTP: black played on E5 by a tap,
      # GnuGo's answer (genmove white, a point that varies from run to run) logged.
      set(AA_GODROID_APK "" CACHE FILEPATH "GoDroid d'F-Droid (com.samthegliderpilot.godroid, versionCode 23), moteur GnuGo ARM seulement")
      if(AA_ARM64 AND AA_GODROID_APK AND EXISTS ${AA_GODROID_APK})
        aa_e2e(process-godroid-arm64 CODE 0 MATCH "cycle : MainActivity.onResume"
          ERROR_MATCH "command: 'genmove white' reply: '[A-HJ][1-9]'"
          FRAME 1080x1920 "505,1195,#000000" "575,1135,#000000" "540,1110,#000000"
          ARGS exec --log-level debug --input "after-frames 1\nsleep 15000\ntap 540 1162\nsleep 2000\ntap 540 1162\nsleep 12000\nquit"
               --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${AA_GODROID_APK} aa.host.ProcessLauncher com.samthegliderpilot.godroid)
      endif()
      # Installation at run time (PackageInstallerService): installer-demo installs basic-activity
      # (pushed to /sdcard) through PackageInstaller sessions as a store does, gets the status
      # through its PendingIntent, sees the new package and starts it: basic-activity runs in its
      # own process, its APK read from the shared /data/app.
      aa_e2e(process-install CODE 0
        MATCH "installation : statut 0 \\(INSTALL_SUCCEEDED\\), paquet com.anyandroid.samples.basic.*installation : com.anyandroid.samples.basic version 1.0, uid [0-9]+, système false, /data/app/com.anyandroid.samples.basic-1/base.apk.*installation : faite pour Android 34.*installation : lancement trouvé.*processus attaché : com.anyandroid.samples.basic \\(un autre processus Windows : true\\).*cycle : MainActivity.onResume\nactivité au premier plan"
        ERROR_MATCH "I/PackageManager: \\[AnyAndroid\\] installé : com.anyandroid.samples.basic \\(uid [0-9]+\\).*I/ActivityManager: Start proc com.anyandroid.samples.basic"
        ARGS exec --push ${S}/basic-activity.apk=/sdcard/install-me.apk
             --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/installer-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.installer --probe aa.host.InstallProbe)
      # The same for an application in several APKs, as a store sends it (split-demo): the base and a
      # feature module in a session, the module of its ABI in a second one that inherits them. Its
      # Application class and an asset come from the feature, libnative.so from the ABI's.
      aa_e2e(process-install-splits CODE 0
        MATCH "parties feature, chemins /data/app/com.anyandroid.samples.split-1/split_feature.apk, ABI x86_64, installateur com.anyandroid.samples.installer.*parties config.x86_64,feature, chemins /data/app/com.anyandroid.samples.split-2/split_config.x86_64.apk,/data/app/com.anyandroid.samples.split-2/split_feature.apk.*événements créée, ouverte, 40 %, 80 %, 90 %, réussie, créée, ouverte, 80 %, 90 %, réussie.*processus attaché : com.anyandroid.samples.split .*cycle : com.anyandroid.samples.nativelib.MainActivity.onResume"
        ERROR_MATCH "installation de base.apk, split_config.x86_64.apk, split_feature.apk.*I/SplitDemo: fichier du module feature"
        ARGS exec --push ${S}/split-demo.apk=/sdcard/install-me.apk --push ${S}/split-demo-feature.apk=/sdcard/install-me-1.apk
             --push ${S}/split-demo-x86_64.apk=/sdcard/install-more/abi.apk
             --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/installer-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.installer --probe aa.host.InstallProbe)
      # What an installation refuses: an older version, another signer, no signature any more, an APK
      # altered since it was signed. The version of the same signer is installed.
      set(each /sdcard/install-each)
      aa_e2e(process-install-signatures CODE 0 GOLDEN process-install-signatures.txt
        ARGS exec --push ${S}/signed-demo-v2.apk=${each}/1.apk --push ${S}/signed-demo-v1.apk=${each}/2.apk
             --push ${S}/signed-demo-other.apk=${each}/3.apk --push ${S}/signed-demo-v3-unsigned.apk=${each}/4.apk
             --push ${S}/signed-demo-altered.apk=${each}/5.apk --push ${S}/signed-demo-v3.apk=${each}/6.apk
             --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/installer-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.installer --probe aa.host.InstallChecksProbe)
      # Updating an application while it runs, its files open in the installer: update-demo's version 1, then 2, then 1 again, which
      # is refused, then a part added without stopping it. On the next start the folders of the versions replaced are gone.
      aa_e2e(process-update CODE 0 GOLDEN process-update.txt
        UNORDERED "(cycle : |activité au|application : |application mise|processus attaché|service : plus)" REJECT "plantage : |échec"
        ARGS exec --push ${S}/update-demo-v1.apk=/sdcard/v1.apk --push ${S}/update-demo-v2.apk=/sdcard/v2.apk
             --push ${S}/update-demo-module.apk=/sdcard/module.apk
             --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/installer-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.installer --probe aa.host.UpdateProbe)
      aa_e2e(process-update-later CODE 0 DATA_OF process-update REJECT "plantage : |échec"
        MATCH "version 2.0, parties .module., (/data/app/com.anyandroid.samples.updating-3)/base.apk.*dossiers .com.anyandroid.samples.updating-3., reste à ôter false.*activité, code de la version 2, nom « Version 2 », nouveau processus, module module, trouve un fichier, la caméra permise"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/installer-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.installer --probe "aa.host.UpdateProbe$Later")
      set_tests_properties(e2e-process-update PROPERTIES FIXTURES_SETUP process-update)
      set_tests_properties(e2e-process-update-later PROPERTIES FIXTURES_REQUIRED process-update)
      # Uninstalling. leaving-demo leaves something everywhere (files, a key, an alarm, an account...) and is uninstalled by the one
      # that installed it while it runs: installed again, it finds nothing, with another uid, those of the others unmoved; its data
      # kept, it finds them. Then by an application that has to ask: the dialog of the image's PackageInstaller, cancelled, then
      # accepted. Then installed again by the first, whose system did not run meanwhile: it finds nothing of its own.
      aa_e2e(process-uninstall CODE 0 GOLDEN process-uninstall.txt
        UNORDERED "(cycle : |activité au|application : |processus attaché|tâche passée|service : plus)" REJECT "plantage : "
        ARGS exec --push ${S}/leaving-demo.apk=/sdcard/leaving.apk --push ${S}/basic-activity.apk=/sdcard/basic.apk
             --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/installer-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.installer --probe aa.host.UninstallProbe)
      aa_e2e(process-uninstall-asked CODE 0 DATA_OF process-uninstall REJECT "plantage : |échec"
        MATCH "à la personne de dire.*v2.ui.UninstallLaunch.onResume.*statut 3 .DELETE_FAILED_ABORTED: Cancelled by user., -5, là.*v2.ui.UninstallLaunch.onResume.*PACKAGE_FULLY_REMOVED, package:com.anyandroid.samples.leaving, uid true, données ôtées, pour tous.*UID_REMOVED, uid true, données ôtées, pour tous.*samples.leaving parti\ndésinstallation : fini"
        ARGS exec --input "after-frames 1\nwait-pixel 820 1110 #4C5E8B 120000\nsleep 1000\ntap 566 1147\nsleep 3000\nwait-pixel 820 1110 #4C5E8B 120000\nsleep 1000\ntap 820 1147\nsleep 120000\nquit"
             --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/share-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.share --probe "aa.host.UninstallProbe$Other")
      aa_e2e(process-uninstall-back CODE 0 DATA_OF process-uninstall REJECT "plantage : |échec"
        MATCH "passager : trouvé rien\npassager : laissé 5 fichiers, une clé, une notification, son canal, une alarme, une tâche, un compte, un raccourci.*désinstallation : fini"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/installer-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.installer --probe "aa.host.UninstallProbe$Back")
      set_tests_properties(e2e-process-uninstall PROPERTIES FIXTURES_SETUP uninstalled)
      set_tests_properties(e2e-process-uninstall-asked PROPERTIES FIXTURES_REQUIRED uninstalled FIXTURES_SETUP uninstalled-asked)
      set_tests_properties(e2e-process-uninstall-back PROPERTIES FIXTURES_REQUIRED "uninstalled;uninstalled-asked")
      # Packages of one identity (android:sharedUserId): the same signer joins it, another is refused, as is the update
      # without it; one that leaves it keeps it and may not come back; a new package that left it has its own. One uid, one name, one set of
      # permissions, and each uses the other's data directory, a process already running too; nobody else does.
      # (A provider answers as soon as it is published, before or after its process says that its Application is created.)
      aa_e2e(process-shared-user CODE 0 GOLDEN process-shared-user.txt UNORDERED "application : "
        ARGS exec --push ${S}/shared-demo-two.apk=${each}/1-deux.apk --push ${S}/shared-demo-impostor.apk=${each}/2-imposteur.apk
             --push ${S}/shared-demo-two-left.apk=${each}/3-deux-quitte.apk --push ${S}/shared-demo-apart.apk=${each}/4-a-part.apk
             --push ${S}/shared-demo-two-leaving.apk=${each}/5-deux-part.apk --push ${S}/shared-demo-two-back.apk=${each}/6-deux-revient.apk
             --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/shared-demo-one.apk aa.host.ProcessLauncher com.anyandroid.samples.sharing.one --probe aa.host.SharedUserProbe)
      # ADR-013 A5: a real application whose native code exists only for arm64-v8a, MuPDF viewer
      # (F-Droid, com.artifex.mupdf.viewer.app 1.28.5a, versionCode 270; libmupdf_java.so for
      # arm64-v8a, armeabi-v7a and x86, no x86_64), given as AA_MUPDF_APK (outside the repository,
      # see tools/fetch-android-inputs.sh). tests/e2e/data/arm64.pdf is pushed to /sdcard and
      # opened by ACTION_VIEW: the page (a blue rectangle, two lines of Helvetica) is rendered by
      # the translated library into a Bitmap through libjnigraphics.
      set(AA_MUPDF_APK "" CACHE FILEPATH "MuPDF viewer d'F-Droid (versionCode 270), code natif arm64 seulement (ADR-013 A5)")
      if(AA_ARM64 AND AA_MUPDF_APK AND EXISTS ${AA_MUPDF_APK})
        aa_e2e(process-mupdf-arm64 CODE 0 MATCH "cycle : com.artifex.mupdf.viewer.DocumentActivity.onResume"
          ERROR_MATCH "I/MuPDF: +Opening document from memory buffer of size 693"
          FRAME 1080x1920 "540,560,#194CCC" "132,790,#000000" "130,900,#000000" "300,900,#FFFFFF" "540,1200,#FFFFFF" "540,50,#292929"
          ARGS exec --push ${E}/data/arm64.pdf=/sdcard/arm64.pdf --input "after-frames 1\nsettle 6000\nquit"
               --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${AA_MUPDF_APK} aa.host.ProcessLauncher com.artifex.mupdf.viewer.app
               --action android.intent.action.VIEW --data file:///sdcard/arm64.pdf --type application/pdf)
      endif()
      if(AA_ARM64)
        # The same application with only lib/arm64-v8a (ADR-013, A4): JNI_OnLoad, RegisterNatives,
        # Java_ methods, direct buffers, AF_UNIX, files and __thread in AArch64 code, translated.
        aa_e2e(process-native-lib-arm64 CODE 0 MATCH "activité au premier plan"
          ERROR_MATCH "I/native-lib: JNI_OnLoad : 1 méthode enregistrée.*I/native-lib: tampon direct : même adresse 1, capacité 16, getInt\\(0\\) 0x12345678.*I/native-lib: JNI variadique : 0x12345678, va_list : 0x12345678 \\(arm64-v8a\\).*I/native-lib: AF_UNIX : 0.*I/native-lib: fichiers et répertoires : 0.*I/native-lib: fil lancé par JNI_OnLoad : 1.*I/native-lib: bloc lu et écrit par son adresse : 0x12345678 0x12345679.*I/native-lib: @CriticalNative : 29993654282.*I/native-lib: second chargement : 1.*I/native-lib: 35 arguments : 26600000000388 \\(attendu\\).*I/native-lib: trame de 600 Ko : 42.*I/native-lib: fichier : 24 octets relus \\(Bonjour du code natif : \\), appel 1 de ce fil"
          # The label ends with "(arm64-v8a)", beyond the x86_64 one's end: 612,175 is in its "8".
          FRAME 1080x1920 "540,70,#1A1B20" "390,165,#787A84" "414,170,#787A84" "612,175,#787A84" "1000,175,#EDEDF6" "540,500,#EDEDF6"
          ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${S}/native-lib-arm64.apk aa.host.ProcessLauncher com.anyandroid.samples.nativelib --until-resumed)
      endif()
      aa_e2e(process-native-lib CODE 0 MATCH "activité au premier plan"
        ERROR_MATCH "I/native-lib: JNI_OnLoad : 1 méthode enregistrée.*I/native-lib: tampon direct : même adresse 1, capacité 16, getInt\\(0\\) 0x12345678.*I/native-lib: AF_UNIX : 0.*I/native-lib: fichiers et répertoires : 0.*I/native-lib: fil lancé par JNI_OnLoad : 1.*I/native-lib: bloc lu et écrit par son adresse : 0x12345678 0x12345679.*I/native-lib: @CriticalNative : 29993654282.*I/native-lib: second chargement : 1.*I/native-lib: 35 arguments : 26600000000388 \\(attendu\\).*I/native-lib: trame de 600 Ko : 42.*I/native-lib: fichier : 24 octets relus \\(Bonjour du code natif : \\), appel 1 de ce fil"
        FRAME 1080x1920 "540,70,#1A1B20" "390,165,#787A84" "414,170,#787A84" "1000,175,#EDEDF6" "540,500,#EDEDF6"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/native-lib.apk aa.host.ProcessLauncher com.anyandroid.samples.nativelib --until-resumed)
      # OpenGL ES, EGL and ANativeWindow from native code (ADR-014, GL3; samples/gl-native): two
      # SurfaceViews, each drawn by a thread of pthread_create. The upper one through its own EGL
      # context: a yellow triangle (upper right), a round point of gl_PointSize (upper left: its
      # centre magenta, the corner of its square the background), four texels blitted from a
      # texture (lower left); the lower one by ANativeWindow_lock in 4x2 RGB565 pixels, enlarged.
      # Before them, an image taken from the application's own SurfaceTexture by ASurfaceTexture.
      # In x86_64 code, then in arm64 code by translation.
      set(gl_native_abis "gl-native:x86_64")
      if(AA_ARM64)
        list(APPEND gl_native_abis "gl-native-arm64:arm64-v8a")
      endif()
      foreach(entry ${gl_native_abis})
        string(REPLACE ":" ";" entry ${entry})
        list(GET entry 0 apk)
        list(GET entry 1 abi)
        aa_e2e(process-${apk} CODE 0 MATCH "activité au premier plan"
          ERROR_MATCH "I/gl-native: fenêtre obtenue 1, la même 1, sans Surface 1.*I/gl-native: ANativeWindow : 1080 pixels de large, géométrie 0, tampon 4x2 pas 4 format 4, zone 0,0,4,2, verrou 0 puis -38.*I/gl-native: ANativeWindow : envoyé 0 puis -38, format 4, hauteur d'origine rendue 1.*I/gl-native: ${abi} : EGL 1.4 \\(1.4 Android META-EGL\\), OpenGL ES 3.0 AnyAndroid, contexte courant 1 1, 0x3000.*I/gl-native: fenêtre : même taille 1, viewport initial 1, format 1 . extensions énumérées 1.*I/gl-native: dlsym : vsnprintf « 7 1.50 ok ».*I/gl-native: dlsym : glClear identique 1, eglGetProcAddress : glGenVertexArraysOES 1, nom inconnu 1.*I/gl-native: framebuffer 0 : lié 1, type par défaut 1, glGetError 0x0.*I/gl-native: géométrie 0 : surface de 64x32, puis celle de la fenêtre 1, glGetError 0x0.*I/gl-native: ASurfaceTexture : attachée 0 puis -38, image de 4x4 envoyée 0 et prise 0, matrice 1 -1 1, heure 1, pixel 336699FF.*I/gl-native: ASurfaceTexture : détachée 0, prise sans contexte -38, glGetError 0x0.*I/gl-native: texture attachée : complète 1.*I/gl-native: 20 images échangées, au rythme de l'écran 1 . pixel relu FF0000FF, glGetError 0x0"
          FRAME 1080x1920 "810,400,#FFFF00" "270,368,#FF00FF" "180,278,#003366" "100,700,#0000FF" "400,700,#FFFFFF"
                "100,900,#FF0000" "400,900,#00FF00" "60,1100,#FF0000" "405,1100,#00FF00" "675,1100,#0000FF"
                "1020,1100,#FFFFFF" "60,1850,#000000" "405,1850,#FFFF00" "675,1850,#FF00FF" "1020,1850,#00FFFF"
          ARGS exec --input "after-frames 1\nsettle 2000\nquit" --bootclasspath ${AA_LIBCORE_DIR}
               --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${S}/${apk}.apk aa.host.ProcessLauncher com.anyandroid.samples.glnative)
        set_tests_properties(e2e-process-${apk} PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      endforeach()
      # libjnigraphics (samples/native-images): native code decodes a GIF image by image and a JPEG
      # to be turned (target size, crop) from its assets into an ARGB_8888 Bitmap, shown twice as
      # large; below it, the PNG that AndroidBitmap_compress wrote of it, read by ImageDecoder;
      # then a RGB_565 Bitmap whose four pixels native code wrote.
      set(native_images_apks native-images)
      if(AA_ARM64)
        list(APPEND native_images_apks native-images-arm64)
      endif()
      foreach(apk ${native_images_apks})
        aa_e2e(process-${apk} CODE 0 MATCH "activité au premier plan"
          ERROR_MATCH "I/native-images: ARGB_8888 : 0, 500x300, pas 2000, format 1, alpha 0, espace 142671872, tampon matériel -1.*I/native-images: anim.gif : ANDROID_IMAGE_DECODER_SUCCESS, image/gif, 4x4, 3 répétitions.*I/native-images: image 1 : 50 ms, 0,0,2,2, ANDROID_IMAGE_DECODER_SUCCESS.*I/native-images: image 4 : 10 ms, 0,3,1,4, ANDROID_IMAGE_DECODER_SUCCESS.*I/native-images: après la dernière : ANDROID_IMAGE_DECODER_FINISHED.*I/native-images: photo.jpg : ANDROID_IMAGE_DECODER_SUCCESS, image/jpeg, 16x32, 0 répétitions.*I/native-images: photo : taille 0, décodage 0, recadrage 0, pas 240, décodage 0.*I/native-images: PNG : écrit 0, rouvert 0, relu 0, identique 1.*I/native-images: JPEG 0, WebP 0 et 0, tous écrits 1 . refus de l'application -2, format inconnu -1.*I/native-images: RGB_565 : 0, 4x1, pas 8, format 4, alpha 1, espace 142671872, tampon matériel -1.*I/native-images: RGB_565 : verrou double, mêmes pixels 1, 0 puis 0.*I/native-images: ALPHA_8 : 0, 4x1, pas 4, format 8, alpha 0, espace 0, tampon matériel -1.*I/native-images: RGBA_F16 : 0, 1x1, pas 8, format 9, alpha 0, espace 411107328, tampon matériel -1.*I/native-images: RGB_565 vu de Java : ff00ff00.*I/native-images: ALPHA_8 vu de Java : aa000000.*I/native-images: RGBA_F16 vu de Java : ffff00ff"
          FRAME 1080x1920 "100,250,#FF0000" "240,190,#0000FF" "280,230,#0000FF" "320,190,#FF0000" "540,290,#00FF00" "440,190,#0000FF"
                "680,230,#0000FF" "760,250,#FFFFFF" "840,310,#00FF00" "940,250,#FF0000" "100,460,#FE0000" "100,640,#0000FE"
                "460,430,#0000FE" "460,500,#FFFFFF"
                "100,850,#FF0000" "240,790,#0000FF" "540,890,#00FF00" "760,850,#FFFFFF" "840,910,#00FF00" "100,1060,#FE0000"
                "100,1240,#0000FE" "460,1030,#0000FE" "60,1450,#FF0000" "950,1450,#FFFF00" "1040,850,#EDEDF6"
          ARGS exec --input "wait-pixel 950 1450 #FFFF00 60000\nquit" --bootclasspath ${AA_LIBCORE_DIR}
               --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${S}/${apk}.apk aa.host.ProcessLauncher com.anyandroid.samples.nativeimages)
      endforeach()
      # The fonts and the services of libandroid (samples/native-system): the fonts of ASystemFontIterator are those of
      # SystemFonts.getAvailableFonts(), and each opens; the one of a text, by AFontMatcher; permissions, processes, the
      # memory of a SharedMemory, and the storage manager's answer; ICU, the image's own libicu.so (x86_64 code, also for
      # an arm64 application). Green: all the fonts agree.
      set(native_system_apks native-system)
      if(AA_ARM64)
        list(APPEND native_system_apks native-system-arm64)
      endif()
      foreach(apk ${native_system_apks})
        aa_e2e(process-${apk} CODE 0 MATCH "activité au premier plan"
          ERROR_MATCH "I/native-system: polices : les mêmes que Java 1, toutes ouvertes 1, plus de 100 1.*I/native-system: sans-serif 400 0, U.0041 : Roboto-Regular.ttf no 0, 400 0 wdth=100000, 2 sur 3.*I/native-system: sans-serif 700 1, U.0041 : Roboto-Regular.ttf no 0, 400 0 wdth=100000, 2 sur 2.*I/native-system: serif 700 1, U.0041 : NotoSerif-BoldItalic.ttf no 0, 700 1, 2 sur 2.*I/native-system: monospace 400 0, U.0041 : DroidSansMono.ttf no 0, 400 0, 2 sur 2.*I/native-system: inconnue 400 0, U.0041 : Roboto-Regular.ttf no 0, 400 0 wdth=100000, 2 sur 2.*I/native-system: sans-serif 400 0, U.3042 : NotoSansCJK-Regular.ttc no 0, 400 0, 2 sur 2.*I/native-system: sans-serif 400 0, U.4E9C : NotoSansCJK-Regular.ttc no 1, 400 0, 1 sur 1.*I/native-system: sans-serif 400 0, U.D83D : NotoColorEmoji.ttf no 0, 400 0, 2 sur 2.*I/native-system: sans-serif 400 0, U.0628 : NotoNaskhArabicUI-Regular.ttf no 0, 400 0, 1 sur 1.*I/native-system: permissions : INTERNET 0 0, CAMERA 0 -1.*I/native-system: processus : 0, pid 1, com.anyandroid.samples.nativesystem, le même uid 1, importance 100, 1 paquet, com.anyandroid.samples.nativesystem.*I/native-system: processus : au-delà 0.*I/native-system: uid : actif 0, importance 100.*I/native-system: mémoire : taille 5000, octet de Java 42, vu de Java 43 . autre objet -1.*I/native-system: libnativehelper : descripteur -1 puis 42, machines 0 1, la mienne 1, arguments -1.*I/native-system: OBB : écrit 1, version 7, paquet com.anyandroid.samples.nativesystem.*I/native-system: OBB : monté 0, état 21, autre fil 1, chemin «  ».*I/native-system: ICU : U.03A9, 3 U.0130, suédois 1, allemand -1, erreurs -127 0, LATIN SMALL LETTER E WITH ACUTE, en_US puis pt_BR"
          FRAME 1080x1920 "500,900,#00FF00"
          ARGS exec --input "wait-pixel 500 900 #00FF00 60000\nquit" --bootclasspath ${AA_LIBCORE_DIR}
               --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${S}/${apk}.apk aa.host.ProcessLauncher com.anyandroid.samples.nativesystem)
      endforeach()
      # /proc and /sys by native code (samples/native-proc): the processors as cpu_features counts them, the threads, the
      # mappings, the descriptors, the refusals. Green: all agrees with what the system says another way.
      set(native_proc_apks native-proc)
      if(AA_ARM64)
        list(APPEND native_proc_apks native-proc-arm64)
      endif()
      foreach(apk ${native_proc_apks})
        aa_e2e(process-${apk} CODE 0 MATCH "activité au premier plan"
          ERROR_MATCH "I/native-proc: processeurs : cpu_features 1, cpuinfo 1, répertoires 1, Java 1, jeu d'instructions 1.*I/native-proc: processus : cmdline 1, comm ples.nativeproc.*I/native-proc: processus : exe /system/bin/app_process64, tid de Java 1.*I/native-proc: fil : nom 1, dans task 1, disparu 1.*I/native-proc: auxv : AT_HWCAP 1.*I/native-proc: maps : code r-xp 1, sans chemin de l'hôte 1.*I/native-proc: maps : données rw-p 1, zéros rw-p .anon:.bss..*I/native-proc: maps : pile rw-p .stack..*I/native-proc: memfd : lien /memfd:essai .deleted., maps rw-s /memfd:essai .deleted..*I/native-proc: memfd : rouvert 1, défait 1.*I/native-proc: memfd : lien fermé 1.*I/native-proc: descripteurs : le répertoire lui-même 1, tous nommés 1.*I/native-proc: refus : version 13, stat 13, net/tcp 13, autre processus 2, /sys 13 . cpuinfo 0.*I/native-proc: tout concorde : 1"
          FRAME 1080x1920 "500,900,#00FF00"
          ARGS exec --input "wait-pixel 500 900 #00FF00 60000\nquit" --bootclasspath ${AA_LIBCORE_DIR}
               --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${S}/${apk}.apk aa.host.ProcessLauncher com.anyandroid.samples.nativeproc)
      endforeach()
      # android.app.NativeActivity (GL3; samples/native-activity): an application without Java
      # code, whose own thread polls its looper (ALooper_pollOnce) for the commands of the
      # activity's callbacks and for its AInputQueue. Its background is the colour an asset
      # gives; the finger leaves a white square, which the instance state brings back when the
      # rotation recreates the activity; the Back key ends it (ANativeActivity_finish). The square is
      # looked at before that (after a point that only the turned display has): the display is black once
      # the window is gone, which the last image may show.
      set(restored "wait-pixel 1700 300 #008080 30000\nwait-pixel 300 700 #FFFFFF 5000\nwait-pixel 210 610 #FFFFFF 5000\nwait-pixel 390 790 #FFFFFF 5000\nwait-pixel 190 700 #008080 5000\nwait-pixel 300 850 #008080 5000\nwait-pixel 900 300 #008080 5000")
      set(activity_abis native-activity)
      if(AA_ARM64)
        list(APPEND activity_abis native-activity-arm64)
      endif()
      foreach(apk ${activity_abis})
        aa_e2e(process-${apk} CODE 0 MATCH "activité au premier plan"
          ERROR_MATCH "I/native-activity: ANativeActivity_onCreate : état 0 octets, carré en -1,-1, dossiers donnés 1.*I/native-activity: configuration : 420 ppp, orientation 1, largeur 411 dp, API 37 \\(activité : 37\\).*I/native-activity: fond.txt : 11 octets, 4 lus puis reste 7, retour 0, relu 11 ; nuances : 2 fichiers dont 2 connus ; absent 1.*I/native-activity: descripteur : compressé -1, stocké 1, 4 octets « bleu », tampon 1, alloué 0.*I/native-activity: boucle : rien -3, bornée -3, ajout 1, rappel -2 \\(1 appel\\), réveil -1, retrait 1 puis -3 \\(1 appel\\).*I/native-activity: capteurs : accéléromètre 0, file 1, événements -1, fin 0.*I/native-activity: cadence : 10 images, 9 écarts réguliers, 10 rappels.*I/native-activity: fenêtre 1080x1920, format 1, contexte courant 1, glGetError 0x0.*I/native-activity: taille de la fenêtre : 1080x1920, la même fenêtre 1.*I/native-activity: doigt levé en 300,700, 1 pointeur, après l'appui 1.*I/native-activity: mouvement passé par Java : identique 1.*I/native-activity: fenêtre rendue.*I/native-activity: fin du fil de l'application.*I/native-activity: activité détruite, images du fil principal : 2.*I/native-activity: ANativeActivity_onCreate : état 8 octets, carré en 300,700, dossiers donnés 1.*I/native-activity: configuration : 420 ppp, orientation 2, largeur 731 dp, API 37 \\(activité : 37\\).*I/native-activity: fond.txt : 11 octets, 4 lus puis reste 7, retour 0, relu 11 ; nuances : 2 fichiers dont 2 connus ; absent 1.*I/native-activity: descripteur : compressé -1, stocké 1, 4 octets « bleu », tampon 1, alloué 0.*I/native-activity: boucle : rien -3, bornée -3, ajout 1, rappel -2 \\(1 appel\\), réveil -1, retrait 1 puis -3 \\(1 appel\\).*I/native-activity: capteurs : accéléromètre 0, file 1, événements -1, fin 0.*I/native-activity: cadence : 10 images, 9 écarts réguliers, 10 rappels.*I/native-activity: fenêtre 1920x1080, format 1, contexte courant 1, glGetError 0x0.*I/native-activity: taille de la fenêtre : 1920x1080, la même fenêtre 1.*I/native-activity: touche passée par Java : identique 1.*I/native-activity: touche Retour : fin demandée.*I/native-activity: fenêtre rendue"
          FRAME 1920x1080
          ARGS exec --input "after-frames 1\nsettle 500\ntap 300 700\nsettle 500\nrotate 90\n${restored}\nsettle 1000\nkey BACK\nsleep 1000\nquit"
               --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${S}/${apk}.apk aa.host.ProcessLauncher com.anyandroid.samples.nativeactivity)
        set_tests_properties(e2e-process-${apk} PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      endforeach()
      # libmediandk (samples/native-media): an application without Java code decodes the MP4 of its
      # assets, a range of the APK's descriptor: the pictures by AMediaCodec's synchronous calls
      # (their CRC-32 as FFmpeg decodes them), the 440 Hz tone (6144 samples: 122.6 crossings) by its
      # callbacks, on the codec's thread; then the MP4 again through an AMediaDataSource, and the pictures of a
      # VP8, a VP9, an AV1, an HEVC, an MPEG-4 and an H.263 file, and a second of a 440 Hz tone through the AMR NB
      # encoder and decoder (6144 samples: 675.8 crossings). It ends when the activity finishes. Skipped without Media Foundation.
      set(media_abis native-media)
      if(AA_ARM64)
        list(APPEND media_abis native-media-arm64)
      endif()
      foreach(apk ${media_abis})
        aa_e2e(process-${apk} CODE 0 MATCH "activité au premier plan.*pile d'activités vide"
          ERROR_MATCH "I/native-media: piste 0 sur 2, plage de l'APK 1 : mime: string\\(video/avc\\), .*I/native-media: codec c2.android.avc.decoder, durée 500 ms, csd-0 de 28 octets, types respectés 1.*I/native-media: images : mime: string\\(video/raw\\), width: int32\\(80\\), height: int32\\(60\\), stride: int32\\(80\\), slice-height: int32\\(60\\), color-format: int32\\(19\\), crop: Rect\\(0, 0, 79, 59\\), rotation-degrees: int32\\(0\\)}.*I/native-media: 5 images, dernière à 400000 us, CRC-32 de la première 26f85dc8 . configure 0, start 0, stop 0.*I/native-media: piste 1 sur 2, plage de l'APK 1 : mime: string\\(audio/mp4a-latm\\), .*I/native-media: son : mime: string\\(audio/raw\\), sample-rate: int32\\(44100\\), channel-count: int32\\(1\\), pcm-encoding: int32\\(2\\), encoder-delay: int32\\(0\\), encoder-padding: int32\\(0\\)}.*I/native-media: 10 tampons, 10240 échantillons, 123 passages par zéro en 6144, erreurs 0, autre fil 1 . appel synchrone -10000, états 0 0 0 0.*I/native-media: source de l'application : 0, lue 1 . 5 images, 2230 octets . à la fin -1 et -1 . retour 0 : temps 0, clé 1.*I/native-media: encodeur 0, codec inconnu 0, multiplexeur 0.*I/native-media: codec c2.android.vp8.decoder, .*I/native-media: 12 images, dernière à 1100000 us, CRC-32 de la première a6db475d . configure 0, start 0, stop 0.*I/native-media: codec c2.android.vp9.decoder, .*I/native-media: 12 images, dernière à 1100000 us, CRC-32 de la première 6594ca37 . configure 0, start 0, stop 0.*I/native-media: codec c2.android.av1-dav1d.decoder, .*I/native-media: 12 images, dernière à 1100000 us, CRC-32 de la première 3c29433f . configure 0, start 0, stop 0.*I/native-media: codec c2.android.hevc.decoder, .*I/native-media: 14 images, dernière à 1300000 us, CRC-32 de la première 4e9e850d . configure 0, start 0, stop 0.*I/native-media: codec c2.android.mpeg4.decoder, .*I/native-media: 12 images, dernière à 1100000 us, CRC-32 de la première 4f96f738 . configure 0, start 0, stop 0.*I/native-media: codec c2.android.h263.decoder, .*I/native-media: 6 images, dernière à 500000 us, CRC-32 de la première f884d302 . configure 0, start 0, stop 0.*I/native-media: AMR : c2.android.amrnb.encoder, états 0 0 0, 50 trames, 1600 octets, type 7, temps réguliers 1 . c2.android.amrnb.decoder, états 0 0 0, 8000 échantillons, 67[4-7] passages par zéro en 6144 . encodeur AMR WB 0.*I/native-media: fin"
          ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${S}/${apk}.apk aa.host.ProcessLauncher com.anyandroid.samples.nativemedia)
        set_tests_properties(e2e-process-${apk} PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      endforeach()
      # The encoders of libmediandk (samples/native-encode): twelve pictures in buffers, twelve drawn by ANativeWindow_lock in
      # an input surface, then in a persistent one for two encoders, and a tone by the callbacks; each is written by
      # AMediaMuxer, read back by AMediaExtractor and decoded. Skipped without the encoders.
      set(encode_abis native-encode)
      if(AA_ARM64)
        list(APPEND encode_abis native-encode-arm64)
      endif()
      set(window_right "configure 0, surface 0, dequeueInputBuffer -10000, fenêtre 128x96, 12 images dessinées, fin 0 . 12 unités, 12 images relues, teintes tenues 1")
      foreach(apk ${encode_abis})
        aa_e2e(process-${apk} CODE 0 MATCH "activité au premier plan.*pile d'activités vide"
          ERROR_MATCH "I/native-encode: codec c2.android.avc.encoder.*I/native-encode: tampons : sans le drapeau -10000, configure 0, start 0 . 12 unités, 2 clés, 1 configuration, 1 format, csd-0 1, écriture 0 . 12 images relues, la dernière à 1100000 us, teintes tenues 1 . signalEndOfInputStream -10005.*I/native-encode: fenetre.mp4 : ${window_right}.*I/native-encode: surface persistante 0.*I/native-encode: persistante-1.mp4 : ${window_right}.*I/native-encode: persistante-2.mp4 : ${window_right}.*I/native-encode: son : configure 0, start 0, 1 configuration, csd-0 1, erreurs 0, écriture 0 . tout relu 1, 441 Hz 1.*I/native-encode: fin"
          ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${S}/${apk}.apk aa.host.ProcessLauncher com.anyandroid.samples.nativeencode)
        set_tests_properties(e2e-process-${apk} PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      endforeach()
      # libOpenSLES and libaaudio (samples/native-sound): an application without Java code plays 250 ms of
      # 440 Hz from the callback of an OpenSL ES buffer queue (25 buffers and the two calls that find nothing
      # left), from an AAudio data callback (25 and the one that stops) and by blocking writes; what the
      # output mixed is summed up: the same samples for the first and the last. The microphone, which there is, is
      # refused: the application does not have the permission. It draws one picture when everything was played, hence
      # the script.
      set(sound_abis native-sound)
      if(AA_ARM64)
        list(APPEND sound_abis native-sound-arm64)
      endif()
      foreach(apk ${sound_abis})
        aa_e2e(process-${apk} CODE 0
          MATCH "activité au premier plan.*sortie audio : piste 1 : 48000 Hz mono, 12000 trames lues, 12000 trames rendues, crête 16383, somme 6c9f1685f71934ab.*sortie audio : piste 2 : 48000 Hz stéréo, 12000 trames lues, 12000 trames rendues, crête 16383, somme abafade727484333.*sortie audio : piste 3 : 48000 Hz mono, 12000 trames lues, 12000 trames rendues, crête 16383, somme 6c9f1685f71934ab"
          ERROR_MATCH "I/native-sound: OpenSL ES : moteur 0 0 0, mixeur 0 0, lecteur 0 0 0.*I/native-sound: OpenSL ES : enregistrement 2.*I/native-sound: OpenSL ES : joué, 27 appels, autre fil 1.*I/native-sound: AAudio : AAUDIO_OK, 48000 Hz, 2 canaux, format 2, partage 1, performance 12, rafale 480, capacité 3840.*I/native-sound: AAudio : rappel : départ 0, AAUDIO_STREAM_STATE_STOPPED, 26 appels, autre fil 1, trames 12000/12000, fermeture 0.*I/native-sound: AAudio : écriture : 480, AAUDIO_STREAM_STATE_STOPPED, trames 12000/12000, fermeture 0.*I/native-sound: AAudio : enregistrement AAUDIO_ERROR_INTERNAL.*I/native-sound: fin"
          ARGS exec --app-in-system-server --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               --audio-summary --input "after-frames 1\nquit"
               ${S}/${apk}.apk aa.host.ProcessLauncher com.anyandroid.samples.nativesound)
        set_tests_properties(e2e-process-${apk} PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]" ENVIRONMENT "AA_HOST_MICROPHONE=tone 1000")
      endforeach()
      # The microphone of native code (samples/native-record, NativeRecordProbe), a sine of 1000 Hz at half scale in place
      # of the host's: refused without the permission; then heard by an AAudio callback, an OpenSL ES queue and AAudio
      # reads, each shown by AudioManager; silence once the application has left the screen.
      # (At 16000 Hz, no sample may fall on the top of the sine: 16069 at least for 16384.)
      set(record_abis native-record)
      if(AA_ARM64)
        list(APPEND record_abis native-record-arm64)
      endif()
      foreach(apk ${record_abis})
        aa_e2e(process-${apk} CODE 0
          MATCH "activité au premier plan.*micro natif : avant la permission : aucun enregistrement.*micro natif : source 6, 48000 Hz, voies 12, codage 4, micro 15, session true.*micro natif : source 5, 16000 Hz, voies 16, codage 2, micro 15, session true.*micro natif : source 6, 16000 Hz, voies 16, codage 2, micro 15, session true.*micro natif : en arrière-plan : rendu muet.*micro natif : terminé"
          ERROR_MATCH "I/native-record: sans la permission : AAudio AAUDIO_ERROR_INTERNAL, OpenSL ES 9.*I/native-record: AAudio : 48000 Hz, 2 canaux, format 2, source 6, performance 10, rafale 960.*I/native-record: AAudio : rappel : départ 0, AAUDIO_STREAM_STATE_STOPPED, autre fil 1 : 24000 trames, 1000 Hz, crête 16[0-3][0-9][0-9].*I/native-record: OpenSL ES : départ 0, [0-9]+ appels, autre fil 1 : 8000 trames, 1000 Hz, crête 16[0-3][0-9][0-9].*I/native-record: AAudio : lecture : 1600 trames, 1000 Hz, crête 16[0-3][0-9][0-9].*I/native-record: AAudio : lecture : enfin 1600 trames, crête 0.*I/native-record: fin"
          ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${S}/${apk}.apk aa.host.ProcessLauncher com.anyandroid.samples.nativerecord --probe aa.host.NativeRecordProbe)
        set_tests_properties(e2e-process-${apk} PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]" ENVIRONMENT "AA_HOST_MICROPHONE=tone 1000")
      endforeach()
      # The sensors of native code (samples/native-sensors, NativeSensorsProbe), made up: faster than 200 Hz with the
      # permission, by the identifier of a queue and by a callback; silence behind the home screen, then again.
      set(sensors_abis native-sensors)
      if(AA_ARM64)
        list(APPEND sensors_abis native-sensors-arm64)
      endif()
      foreach(apk ${sensors_abis})
        aa_e2e(process-${apk} CODE 0
          MATCH "capteurs natifs : avec la permission : 2500 µs.*capteurs natifs : prête true.*tâche passée en arrière-plan.*capteurs natifs : silence true.*activité au premier plan.*capteurs natifs : finie true"
          ERROR_MATCH "I/native-sensors: 2 capteurs.*: 1 android.sensor.accelerometer, « Simulated accelerometer », 2500 µs, mode 0, résolution 10/1000.*: 5 android.sensor.light, « Simulated light », 0 µs, mode 1, résolution 1000/1000.*: gyroscope 0, lumière qui réveille 0.*: refus : période -22, non activé -22, rien à lire -1.*: accéléromètre : 0, 100 mesures : 50 0 975 /100, précision 3, dans l'ordre 1.*: au plus vite : plus de 250 Hz.*: ralenti : 0, 20 Hz au plus.*: lumière : 0, 250 puis 40.*: derrière l'écran d'accueil : silence.*: revenue : 1, lumière 40.*: arrêt : 0, 0 mesure, encore -22 . fin 0 0"
          ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${S}/${apk}.apk aa.host.ProcessLauncher com.anyandroid.samples.nativesensors --probe aa.host.NativeSensorsProbe)
        set_tests_properties(e2e-process-${apk} PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]" ENVIRONMENT "AA_HOST_SENSORS=accelerometer=0.5,0,9.75 light=250@1500:40")
      endforeach()
      # AMediaCodec on the window of an activity without Java code (samples/native-video): pictures
      # released at once and at their time, onFrameRendered, the last one stretched over the window.
      set(video_abis native-video)
      if(AA_ARM64)
        list(APPEND video_abis native-video-arm64)
      endif()
      foreach(apk ${video_abis})
        aa_e2e(process-${apk} CODE 0 MATCH "activité au premier plan"
          ERROR_MATCH "I/native-video: images : mime: string\\(video/raw\\), width: int32\\(96\\), height: int32\\(64\\), .*color-format: int32\\(2130708361\\).*I/native-video: fenêtre 1080x1920 . 3 images rendues 0 . montrées 3, dans l'ordre 1, jamais en avance 1, autre fil 1 . surface 0, aucune -10000 . états 0 0 0 0"
          FRAME 1080x1920 "200,700,#FF0000" "880,700,#00FF01" "200,1700,#0100FF" "880,1700,#FFFFFF"
          ARGS exec --input "after-frames 1\nsleep 8000\nquit" --bootclasspath ${AA_LIBCORE_DIR}
               --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${S}/${apk}.apk aa.host.ProcessLauncher com.anyandroid.samples.nativevideo)
        set_tests_properties(e2e-process-${apk} PROPERTIES SKIP_REGULAR_EXPRESSION "\\[SKIP\\]")
      endforeach()
      # ASurfaceControl and SurfaceControl.Transaction.setBuffer (samples/native-surface): a window made of layers, each with
      # its place, the part of its picture, its turn, its color and its order; the callbacks of their transactions. In a child
      # process, whose pictures the first one composes, and in the process that composes them.
      set(surface_runs native-surface native-surface-single-process)
      if(AA_ARM64)
        list(APPEND surface_runs native-surface-arm64)
      endif()
      foreach(run ${surface_runs})
        string(REPLACE "-single-process" "" apk ${run})
        set(processes)
        if(NOT run STREQUAL apk)
          set(processes --single-process)
        endif()
        aa_e2e(process-${run} CODE 0 MATCH "activité au premier plan"
          ERROR_MATCH "I/native-surface: transaction appliquée : 13 couches, la nôtre 1 fois, heure 1, tampon prêt -1.*transaction affichée : 13 couches, la nôtre 1 fois, heure 1, tampon prêt -1.*descripteurs : -1, -1.*première image : 1 appliquée, 1 affichée, 0 tampon rendu.*tampon 1 rendu, descripteur -1.*images suivantes : 4 affichées, 4 tampons rendus, dans l'ordre 1, autre fil 1.*tampon 9 rendu, descripteur -1.*couches retirées : 5 tampons rendus.*SurfaceControl de Java : même pointeur 1.*tampon de Java rendu : true"
          FRAME 1080x1920 "180,240,#FF0000" "340,240,#00FF00" "180,320,#0000FF" "340,320,#FFFF00" "96,240,#FFFFFF" "424,240,#FFFFFF"
                "510,240,#00FF00" "810,320,#FFFF00" "824,240,#FFFFFF"
                "140,580,#0000FF" "220,580,#FF0000" "220,740,#00FF00" "140,740,#FFFF00"
                "580,540,#FF0000" "680,540,#FFFFFF" "580,600,#FFFFFF"
                "300,1150,#0000FF" "190,1090,#8080FF" "504,1150,#FFFFFF"
                "610,1010,#FF00FF" "720,1120,#FF00FF" "800,1200,#00FF00" "940,1040,#FF0000"
                "140,1540,#FFFFFF" "340,1540,#FFFFFF"
                "680,1440,#00FF00" "840,1440,#FF0000" "680,1490,#FFFFFF" "180,1780,#00FFFF" "340,1780,#FF00FF"
          ARGS exec ${processes} --input "after-frames 1\nsleep 3000\nquit" --bootclasspath ${AA_LIBCORE_DIR}
               --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${S}/${apk}.apk aa.host.ProcessLauncher com.anyandroid.samples.nativesurface)
      endforeach()
      # J8 (input scripts: steps on separate lines, ';' being CMake's list
      # separator): two taps on the button reach View.onClick through the input
      # dispatcher; the label reads "Clics : 2" (the "2": ink on its base at
      # 115,256, background at 124,248 where a "3" has ink).
      aa_e2e(process-input CODE 0 GOLDEN process-input.txt
        FRAME 1080x1920 "540,28,#1A1B20" "28,244,#787A84" "115,256,#787A84" "124,248,#EDEDF6" "300,300,#D6D7D7"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --trace-input
             --input "after-frames 1\nsettle 1500\ntap 540 332\nsettle 1500\ntap 540 332\nsettle 1500\nquit"
             ${S}/basic-activity.apk aa.host.ProcessLauncher com.anyandroid.samples.basic)
      # J8: BACK on the root activity, started from the home screen with a main
      # intent, moves the task to the back as Android 12+ does (onPause, onStop,
      # no onDestroy: ActivityClientController.shouldMoveTaskToBack); without a
      # home screen to show, the process then ends.
      aa_e2e(process-back CODE 0 GOLDEN process-back.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --trace-input --input "after-frames 1\nsettle 1500\nkey BACK\nsettle 3000\nquit"
             ${S}/basic-activity.apk aa.host.ProcessLauncher com.anyandroid.samples.basic)
      # J9: the third click shows a text toast (the queue of NotificationManagerService, the
      # framework's ToastPresenter and transient_notification): its window, laid out by the
      # framework's WindowLayout, sits centered 48dp above the bottom, over the activity, in the
      # layer tree the compositor walks. Probes: the action bar, the "3" of "Clics : 3", two
      # letters of "Trois clics !".
      aa_e2e(process-toast CODE 0 GOLDEN process-toast.txt
        FRAME 1080x1920 "540,28,#1A1B20" "124,248,#7B7D86" "505,1741,#30323A" "561,1737,#30323A"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --trace-input
             --input "after-frames 1\nsettle 1500\ntap 540 332\nsettle 1000\ntap 540 332\nsettle 1000\ntap 540 332\nsleep 1200\nquit"
             ${S}/basic-activity.apk aa.host.ProcessLauncher com.anyandroid.samples.basic)
      # J9: navigation on the activity stack of the host's ActivityTaskService. A tap on
      # "Ouvrir le détail" starts DetailActivity with an extra (onPause, onCreate, onStart,
      # onResume, then onStop of MainActivity); the frame shows the detail screen.
      # Probes: the title "Détail" (no ink where "Navigation" has some), the message received,
      # the button's background where "OUVRIR LE DÉTAIL" has ink.
      aa_e2e(process-nav CODE 0 GOLDEN process-nav.txt
        FRAME 1080x1920 "540,28,#1A1B20" "48,75,#E1E1E2" "245,77,#1A1B20" "27,177,#787A84" "670,261,#D6D7D7"
              "540,1000,#EDEDF6"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --trace-input --input "after-frames 1\nsettle 1500\ntap 540 261\nsettle 3000\nquit"
             ${S}/two-screens.apk aa.host.ProcessLauncher com.anyandroid.samples.nav)
      # ... back by the button (finish()), then again by the BACK key: MainActivity
      # comes back to the front each time, DetailActivity is destroyed.
      # Probes: the main screen again (title "Navigation", no message, "OUVRIR LE DÉTAIL").
      aa_e2e(process-nav-back CODE 0 GOLDEN process-nav-back.txt
        FRAME 1080x1920 "540,28,#1A1B20" "245,77,#E1E1E2" "27,177,#EDEDF6" "670,261,#30323A" "540,1000,#EDEDF6"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --trace-input
             --input "after-frames 1\nsettle 1500\ntap 540 261\nsettle 3000\ntap 540 261\nsettle 3000\ntap 540 261\nsettle 3000\nkey BACK\nsettle 3000\nquit"
             ${S}/two-screens.apk aa.host.ProcessLauncher com.anyandroid.samples.nav)
      # ... and what a closed window leaves (WindowState.setClientSurface and destroySurface,
      # RequestedLayerState::canBeDestroyed): after three round trips, the tree has the two layers
      # of the only window left, its container and the application's own.
      aa_e2e(process-nav-layers CODE 0
        ERROR_MATCH "couche\\(s\\) libérée\\(s\\), 2 dans l'arbre :[^\n]*DetailActivity"
        FRAME 1080x1920 "540,28,#1A1B20" "245,77,#E1E1E2" "27,177,#EDEDF6" "670,261,#30323A" "540,1000,#EDEDF6"
        ARGS exec --log-level debug --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 1500\ntap 540 261\nsettle 2000\nkey BACK\nsettle 2000\ntap 540 261\nsettle 2000\nkey BACK\nsettle 2000\ntap 540 261\nsettle 2000\nkey BACK\nsettle 6000\nquit"
             ${S}/two-screens.apk aa.host.ProcessLauncher com.anyandroid.samples.nav)
      # J10: broadcasts. The activity registers a receiver (priority 10, RECEIVER_NOT_EXPORTED),
      # the manifest declares another (priority 5), then: a broadcast for its package reaches
      # both, the registered one first; an implicit one only the registered one (a manifest
      # receiver of an app targeting 26+ is skipped: "Background execution not allowed");
      # an ordered one goes from the registered receiver to the manifest one, each adding to
      # the result, then to its result receiver; a PendingIntent.getBroadcast sent reaches both,
      # as AlarmManager sends one. The receivers write what they got.
      aa_e2e(process-broadcast CODE 0 GOLDEN process-broadcast.txt
        ERROR_MATCH "Background execution not allowed: receiving Intent [{] act=com.anyandroid.samples.broadcast.PING"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 1500\nquit"
             ${S}/broadcast-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.broadcast)
      # G5: bound services (ActiveServices.bindServiceLocked): an implicit intent limited to the
      # package creates the service (BIND_AUTO_CREATE), onBind's binder reaches the first
      # connection, a second connection of the same intent gets it without another onBind, the
      # last unbind calls onUnbind and, nothing keeping the service, onDestroy. Then a service of
      # another process (android:process=":remote"), called from the main thread: the call runs
      # on a binder thread, and its wait for a message of the main thread (Volley's case) is
      # served while the caller waits (ProcessBinder; without it, a deadlock).
      # Its :remote service runs in a process of its own (ADR-011, the default): the wait covers
      # that process's start-up. That service adds a window (WindowManager.addView, 800x400 at the
      # centre, green): drawn by the :remote process, composed by the first one (ADR-012 M2a).
      # Probes: the window's green inside its bounds, the activity's background around it.
      aa_e2e(process-bind CODE 0 GOLDEN process-bind.txt
        FRAME 1080x1920 "540,1000,#2E7D32" "300,1100,#2E7D32" "900,800,#2E7D32" "540,600,#EDEDF6" "100,1000,#EDEDF6"
              "540,1300,#EDEDF6"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 1500\nsleep 30000\nquit"
             ${S}/bind-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.bind)
      # ADR-012 M2b: a tap on that window, read by the dispatcher of the first process, reaches its
      # receiver in the :remote process (its click listener prints and paints the window blue), and
      # the event's end goes back to the dispatcher. Probes: blue where green was, the activity
      # around it.
      aa_e2e(process-bind-touch CODE 0 MATCH "distant : appui reçu par com\\.anyandroid\\.samples\\.bind:remote"
        FRAME 1080x1920 "540,1000,#1565C0" "300,1100,#1565C0" "900,800,#1565C0" "540,600,#EDEDF6" "100,1000,#EDEDF6"
        ARGS exec --trace-input --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 1500\nsleep 12000\ntap 540 1000\nsettle 1500\nsleep 2000\nquit"
             ${S}/bind-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.bind)
      # ADR-012 M2c: an activity with android:process=":remote", started by an activity of the
      # first process (OpenRemote, by its action), is launched in the :remote process (its
      # LaunchActivityItem goes to that process's thread, started for it), drawn there and composed
      # by the first process; a tap on it reaches its click listener there. Probes: purple (after
      # the tap) where it shows, nothing of the first process's activity left on top.
      aa_e2e(process-bind-activity CODE 0
        MATCH "distant : RemoteActivity touchée dans com\\.anyandroid\\.samples\\.bind:remote"
        FRAME 1080x1920 "540,1000,#6A1B9A" "100,400,#6A1B9A" "900,1700,#6A1B9A"
        ARGS exec --trace-input --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE}
             --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 1500\nsleep 20000\ntap 540 1000\nsettle 1500\nsleep 1000\nquit"
             ${S}/bind-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.bind
             --action com.anyandroid.samples.bind.OPEN_REMOTE)
      # ADR-012 M2e: with a system_server of its own (exec --system-server), the application's
      # main process is a child: the whole scenario above runs there and in :remote.
      aa_e2e(process-bind-system-server CODE 0
        MATCH "tube distant : message de com\\.anyandroid\\.samples\\.bind:remote"
        ARGS exec --system-server --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE}
             --host-dex ${AA_HOST_DEX} --input "after-frames 1\nsettle 1500\nsleep 30000\nquit"
             ${S}/bind-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.bind)
      # ADR-012 M1 bis: an explicit broadcast to the exported receiver of an application of the
      # image (DeskClock's AlarmInitReceiver, which logs the action it gets): delivered in that
      # package's own process, started for it with its APK and uid.
      aa_e2e(process-bind-other-receiver CODE 0
        MATCH "processus attaché : com\\.android\\.deskclock \\(un autre processus Windows : true\\)"
        ERROR_MATCH "AlarmInitReceiver com\\.anyandroid\\.samples\\.bind\\.HELLO"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsleep 15000\nquit"
             ${S}/bind-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.bind
             --action com.anyandroid.samples.bind.PING_OTHER)
      # An activity that kills its process at its first creation (Process.killProcess, as GmsCore
      # restarts itself): the run goes on, the process is started again and the activity
      # recreated there (appDiedLocked). Probe: its teal background.
      aa_e2e(process-bind-self-restart CODE 0 MATCH "principal : processus relancé, activité recréée"
        FRAME 1080x1920 "540,1000,#00838F" "900,1700,#00838F"
        ARGS exec --system-server --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE}
             --host-dex ${AA_HOST_DEX} --input "after-frames 1\nsettle 2000\nsleep 3000\nquit"
             ${S}/bind-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.bind
             --action com.anyandroid.samples.bind.SELF_RESTART)
      # Providers and processes (ProvidersProbe): a file of Contacts' provider, which is not
      # exported, read by the application only between grantUriPermission and revokeUriPermission; the stable
      # and unstable references of ContentProviderHelper; the death of the provider's process (its
      # client told, its state summary in ApplicationExitInfo, started again on demand); the uid
      # observers. Another application is refused the observers.
      aa_e2e(process-providers CODE 0 GOLDEN process-providers.txt UNORDERED "(processus attaché|application) : "
        ARGS exec --system-server --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE}
             --host-dex ${AA_HOST_DEX} ${S}/bind-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.bind
             --probe aa.host.ProvidersProbe --action com.anyandroid.samples.bind.PING_OTHER)
      # The URI permissions an application keeps ("uri_grants", UriGrantsProbe): taken, listed, taken back; then the same
      # device started again: still there, read, let go.
      aa_e2e(process-uri-grants CODE 0 GOLDEN process-uri-grants.txt
        UNORDERED "(processus attaché|application) : "
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/basic-activity.apk aa.host.ProcessLauncher com.anyandroid.samples.basic --probe aa.host.UriGrantsProbe)
      aa_e2e(process-uri-grants-restart CODE 0 GOLDEN process-uri-grants-restart.txt DATA_OF process-uri-grants
        UNORDERED "(processus attaché|application) : "
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/basic-activity.apk aa.host.ProcessLauncher com.anyandroid.samples.basic --probe aa.host.UriGrantsProbe)
      set_tests_properties(e2e-process-uri-grants PROPERTIES FIXTURES_SETUP uri-grants)
      set_tests_properties(e2e-process-uri-grants-restart PROPERTIES FIXTURES_REQUIRED uri-grants)
      # A file that an application copies may be read by the one that reads the clipboard, while it is there.
      aa_e2e(process-clipboard-uri CODE 0 GOLDEN process-clipboard-uri.txt
        UNORDERED "(processus attaché|application) : "
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/basic-activity.apk aa.host.ProcessLauncher com.anyandroid.samples.basic --probe aa.host.ClipboardUriProbe)
      aa_e2e(process-providers-refused CODE 0
        MATCH "observateur : SecurityException : Permission Denial: registerUidObserver from pid=N, uid=N requires android\\.permission\\.PACKAGE_USAGE_STATS"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform
             --probe aa.host.ProvidersProbe)
      # Notification delegates (NotificationDelegateProbe): DeskClock, in its own process, posts and
      # cancels for the application that named it, and is refused before and after; the channel
      # groups, live updates and the do-not-disturb access.
      aa_e2e(process-notification-delegate CODE 0 GOLDEN process-notification-delegate.txt
        UNORDERED "(processus attaché|application) : "
        ARGS exec --system-server --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE}
             --host-dex ${AA_HOST_DEX} ${S}/bind-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.bind
             --probe aa.host.NotificationDelegateProbe --action com.anyandroid.samples.bind.PING_OTHER)
      # Packages and users (PackageFactsProbe): signatures compared, shared libraries, restrictions,
      # the data loader of an install session; refused to an application, answered to Settings
      # (uid 1000).
      aa_e2e(process-package-facts CODE 0 GOLDEN process-package-facts.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.PackageFactsProbe)
      # Accessibility services, role holders, Advanced Protection (WatchersProbe): an application, then
      # Settings (uid 1000), which may also watch the roles.
      aa_e2e(process-watchers CODE 0 GOLDEN process-watchers.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.WatchersProbe)
      # What the device has not (GNSS, widgets, battery history, recorded traffic, biometric sensors) and
      # the room for files (DeviceAnswersProbe): an application, then Settings (uid 1000).
      aa_e2e(process-device-answers CODE 0 GOLDEN process-device-answers.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform
             --probe aa.host.DeviceAnswersProbe)
      # The clock and the time zone (TimeProbe): refused to an application, answered to Settings
      # (uid 1000, process-time-system).
      aa_e2e(process-time CODE 0 GOLDEN process-time.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.TimeProbe)
      set(recovery_push "")
      foreach(f cert.xml sig.xml cert-old.xml sig-old.xml root.der)
        list(APPEND recovery_push --push ${CMAKE_SOURCE_DIR}/samples/recovery-certificates/${f}=/data/local/tmp/recovery-${f})
      endforeach()
      # The recovery of the keys (RecoveryProbe): refused without RECOVER_KEYSTORE; answered to
      # Settings (uid 1000) with the signed files of samples/recovery-certificates.
      aa_e2e(process-recovery-refused CODE 0
        MATCH "secrets : SecurityException : Caller N doesn't have RecoverKeyStore permission"
        REJECT "erreur [0-9]|accepté"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${recovery_push}
             ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.RecoveryProbe)
      # Then BACK: the key goes to the :remote activity, whose finish request comes back across
      # processes (onBackPressed, requestFinish); it finishes there and OpenRemote, of the first
      # process, resumes. Probe: OpenRemote's background where the :remote window was.
      aa_e2e(process-bind-activity-back CODE 0 MATCH "relâchement de la touche BACK → traité"
        FRAME 1080x1920 "540,1000,#EDEDF6" "900,1700,#EDEDF6"
        ARGS exec --trace-input --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE}
             --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 1500\nsleep 20000\nkey BACK\nsettle 1500\nsleep 2000\nquit"
             ${S}/bind-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.bind
             --action com.anyandroid.samples.bind.OPEN_REMOTE)
      # G5: accounts with an authenticator of the APK (res/xml/authenticator.xml): its type is
      # found, an account added and read back, getAuthToken binds the authenticator's service
      # and saves the token it gives (a second request is answered from the database without
      # calling it), removeAccount asks getAccountRemovalAllowed then removes the account.
      aa_e2e(process-accounts CODE 0 GOLDEN process-accounts.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 1500\nquit"
             ${S}/accounts-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.accounts)
      # 300 questions (getAccountsByTypeAndFeatures) from three threads at once: each one binds the
      # authenticator's service, asks it and unbinds, so the service is stopped, started and bound
      # by several at the same time (AccountQuestionsProbe). None may stay without an answer.
      aa_e2e(process-accounts-questions CODE 0 MATCH "questions : 200 avec le compte, 100 sans, 0 sans réponse"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/accounts-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.accounts
             --probe aa.host.AccountQuestionsProbe)
      # J10: startActivityForResult. The result set before finish() reaches onActivityResult of
      # the activity that asked, before its onResume (ActivityResultItem); an activity that
      # finishes without setResult gives RESULT_CANCELED and no data.
      aa_e2e(process-result CODE 0 GOLDEN process-result.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 2000\nquit"
             ${S}/result-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.result)
      # J10: launch modes and intent flags (ActivityStarter in one task): singleTop delivers
      # onNewIntent, CLEAR_TOP|SINGLE_TOP finishes what is above, NO_HISTORY finishes the activity
      # once covered, REORDER_TO_FRONT brings an instance forward, singleTask clears above it.
      # Activity.startActivities and Context.startActivities (StartActivitiesProbe): only the last
      # activity is created, the one below it when it finishes; an absent activity throws, the ones
      # before it stay; a task cleared by the first intent.
      aa_e2e(process-start-activities CODE 0
        MATCH "plusieurs activités : la dernière devant, exception aucune, créées 2, même tâche true\n.*plusieurs activités : puis celle d'en dessous\n.*plusieurs activités : la seconde absente, exception ActivityNotFoundException, la première reste\n.*plusieurs activités : tâche vidée, exception aucune, créées 1\n.*plusieurs activités : puis la nouvelle racine\n"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${S}/two-screens.apk aa.host.ProcessLauncher com.anyandroid.samples.nav --probe aa.host.StartActivitiesProbe)
      aa_e2e(process-launchmode CODE 0 GOLDEN process-launchmode.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 2500\nquit"
             ${S}/launchmode-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.launchmode)
      # J10: activity pending intents (PendingIntentRecord.sendInner): getActivity().send(),
      # getActivities (only the last shown, the first one when it finishes),
      # startIntentSenderForResult (the result comes back) and an alarm opening an activity.
      aa_e2e(process-pending CODE 0 GOLDEN process-pending.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1
settle 3000
quit"
             ${S}/pending-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.pending)
      # G3: menus. A PopupMenu (ListPopupWindow in a sub-panel window, placed under its anchor by
      # PopupWindow.findDropDownPosition) where a touch picks the second item, then the options
      # menu in the action bar's overflow (its own popup), where a touch picks its item.
      aa_e2e(process-menu CODE 0 GOLDEN process-menu.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1
settle 1000
tap 100 200
settle 1500
tap 100 440
settle 1500
tap 1030 73
settle 1500
tap 700 73
settle 1500
quit"
             ${S}/menu-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.menu)
      # G3: rotation. The input script turns the device (rotate, as the sensor would): an
      # activity without configChanges is relaunched (its saved state comes back), one with
      # configChanges gets onConfigurationChanged, one with screenOrientation="landscape" turns
      # the display before its launch, and a stopped one is relaunched when it comes back.
      aa_e2e(process-rotation CODE 0 GOLDEN process-rotation.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1
settle 1000
rotate 90
settle 1500
tap 500 500
settle 1500
rotate 0
settle 1500
tap 500 900
settle 1500
key BACK
settle 1500
key BACK
settle 1500
quit"
             ${S}/rotation-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.rotation)
      # G3: several tasks. A different taskAffinity with FLAG_ACTIVITY_NEW_TASK makes a new task,
      # an activity started from it goes in it, a singleInstance one gets its own, what it starts
      # goes to the task of its affinity (brought to front), moveTaskToBack brings the next task,
      # and a task emptied by finish() gives way to the one behind; getTaskId, isTaskRoot and
      # getRunningTasks at each step.
      aa_e2e(process-tasks CODE 0 GOLDEN process-tasks.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1
settle 3000
quit"
             ${S}/tasks-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.tasks)
      # G3: sound. AudioTrack on the AudioFlinger-like mixer (48 kHz stereo): a static 441 Hz
      # tone at 22050 Hz mono with a marker at its end (resampled), then a stream of a 1 kHz
      # square wave in stereo float, written blocking, stopped and played to its end; then
      # MediaPlayer on an Ogg Vorbis alarm of the system image (prepareAsync, seekTo, start, the
      # end) and on a file that is not sound (MEDIA_ERROR 1, -1010); SoundPool (a sound of the image
      # loaded and played at twice the speed, a stream refused); an MP3 asset (openFd, prepare,
      # played to its end). With --audio-summary nothing
      # reaches the host's device; each track's rendered output is summed up. MediaPlayer's
      # setDataSource asks for MediaProvider's uid (FileUtils.getMediaProviderAppId): the index of
      # the image's packages is built then (about 3 s, the APEX modules being read whole), hence
      # the wait.
      # Its ringtone comes from MediaProvider, in its own process (ADR-012 M1 bis), as on a phone,
      # where it is already up: the wait covers its start (its runtime, then its database). What
      # it prints comes when it is ready, before or after the end of a 250 ms sound.
      # Audio summary (--audio-summary) of the first process: the application's main process stays
      # there (--app-in-system-server, ADR-012 M2e), its sound with it.
      aa_e2e(process-sound CODE 0 GOLDEN process-sound.txt UNORDERED "com[.]android[.]providers[.]media"
        ARGS exec --app-in-system-server --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --audio-summary --input "after-frames 1
sleep 40000
settle 9000
quit"
             ${S}/sound-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.sound)
      # G5: jobs run (JobServiceContext): bound with BIND_AUTO_CREATE, startJob, IJobCallback. A
      # chain where each job schedules the next: no constraint (onStartJob false), a minimum
      # latency of 500 ms, a network required (satisfied by the device's Ethernet network: run
      # at once, before its override deadline), two work items dequeued and completed, a job cancelled while
      # it runs (onStopJob, STOP_REASON_CANCELLED_BY_APP).
      aa_e2e(process-jobs CODE 0 GOLDEN process-jobs.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1
settle 3000
quit"
             ${S}/jobs-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.jobs)
      # Diagnostics: with AA_STACKS_AFTER_MS, ProcessLauncher writes every thread's Java stack to
      # the error output after that delay (the main thread at least, down to ProcessLauncher.main),
      # well within the 3 s the run lasts after its first frame, however fast it started.
      aa_e2e(process-stacks CODE 0 ERROR_MATCH "pile de « main » \\([A-Z_]+\\) :.*at aa\\.host\\.ProcessLauncher\\.main"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 3000\nquit"
             ${S}/basic-activity.apk aa.host.ProcessLauncher com.anyandroid.samples.basic)
      set_tests_properties(e2e-process-stacks PROPERTIES ENVIRONMENT "AA_STACKS_AFTER_MS=1500")
      # J9: a dialog of the framework (AlertDialog, its Material layout) over the activity:
      # its window centered by the framework's WindowLayout, the Dimmer's black layer of
      # alpha 0.6 (the theme's backgroundDimAmount) below it. Probes: the action bar and the
      # window behind at 40 %, the dialog's surface, the "Q" of its title, the "I" of "OUI".
      aa_e2e(process-dialog CODE 0 GOLDEN process-dialog.txt
        FRAME 1080x1920 "540,28,#0A0A0C" "540,1500,#5F5F62" "540,1000,#EDEDF6" "139,829,#30323A"
              "918,1092,#4B5D8B"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --trace-input --input "after-frames 1\nsettle 1500\ntap 540 261\nsettle 2000\nquit"
             ${S}/dialog-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.dialog)
      # ... "OUI" calls the activity's DialogInterface.OnClickListener and dismisses the dialog:
      # the label reads "Réponse : oui" (ink at 174,175 where "aucune" has none, none at 254,172
      # where it has), no dim, no dialog.
      aa_e2e(process-dialog-answer CODE 0 GOLDEN process-dialog-answer.txt
        FRAME 1080x1920 "540,28,#1A1B20" "540,1500,#EDEDF6" "174,175,#787A84" "254,172,#EDEDF6"
              "540,1000,#EDEDF6"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --trace-input
             --input "after-frames 1\nsettle 1500\ntap 540 261\nsettle 2000\ntap 894 1093\nsettle 2000\nquit"
             ${S}/dialog-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.dialog)
      # ... BACK goes to the dialog, which has the focus, and cancels it (Dialog.onKeyUp; its
      # window is gone before the key's release is finished, which InputDispatcher then drops);
      # the focus is back on the activity: the next BACK moves its task to the back.
      aa_e2e(process-dialog-back CODE 0 GOLDEN process-dialog-back.txt
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --trace-input
             --input "after-frames 1\nsettle 1500\ntap 540 261\nsettle 2000\nkey BACK\nsettle 2000\nkey BACK\nsettle 3000\nquit"
             ${S}/dialog-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.dialog)
      # G3: runtime permissions. The application (targetSdk 34) asks for CAMERA, a dangerous
      # permission that starts denied (checkSelfPermission). Activity.requestPermissions starts
      # the PermissionController of the image's permission module (an APEX), whose package
      # getPermissionControllerPackageName finds, in its own process: its real
      # GrantPermissionsActivity shows the request over a dim layer of alpha 0.6 (its window's
      # dimAmount) over the application, kept visible and paused under this translucent activity
      # (no onStop). Probes: the dimmed application window and action bar, the dialog's surface, the camera icon, the stem of the bold
      # "P" of "Permissions" (the application's label), the "While using the app" and "Don't
      # allow" buttons.
      aa_e2e(process-permission-dialog CODE 0 GOLDEN process-permission-dialog.txt
        FRAME 1080x1920 "540,200,#333333" "540,60,#0A0A0C" "540,560,#EDEDF6" "508,622,#4B5D8B" "360,745,#30323A"
              "200,992,#4C5E8B" "200,1286,#4C5E8B"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsleep 30000\nsettle 3000\nquit"
             ${S}/permission-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.permission)
      # ... "While using the app" grants it (IPermissionManager.grantRuntimePermission, the
      # camera op's uid mode, USER_SET): the dialog finishes with its result, the application gets
      # PERMISSION_GRANTED in onRequestPermissionsResult and checkSelfPermission agrees (the
      # permission cache of its process invalidated); its window turns green under its action
      # bar, the "C" of its label inked, no dialog left.
      aa_e2e(process-permission-allow CODE 0 GOLDEN process-permission-allow.txt
        FRAME 1080x1920 "540,28,#1A1B20" "4,175,#787A84" "540,1000,#00A000" "300,1420,#00A000" "20,1800,#00A000"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --trace-input --input "after-frames 1\nsleep 30000\nsettle 3000\ntap 540 992\nsettle 5000\nquit"
             ${S}/permission-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.permission)
      # ... the grant outlives the run (runtime-permissions.xml of the permission module's
      # device-protected data): started again on the same data, the application holds CAMERA
      # from the start, asks nothing, and is green at once.
      aa_e2e(process-permission-restart CODE 0 GOLDEN process-permission-restart.txt DATA_OF process-permission-allow
        FRAME 1080x1920 "540,28,#1A1B20" "4,175,#787A84" "540,1000,#00A000" "20,1800,#00A000"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 3000\nquit"
             ${S}/permission-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.permission)
      set_tests_properties(e2e-process-permission-allow PROPERTIES FIXTURES_SETUP permission-granted)
      set_tests_properties(e2e-process-permission-restart PROPERTIES FIXTURES_REQUIRED permission-granted)
      # ... "Don't allow" denies it (USER_SET): PERMISSION_DENIED, still denied, red window.
      aa_e2e(process-permission-deny CODE 0 GOLDEN process-permission-deny.txt
        FRAME 1080x1920 "540,28,#1A1B20" "4,175,#787A84" "540,1000,#C00000" "300,1420,#C00000" "20,1800,#C00000"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --trace-input --input "after-frames 1\nsleep 30000\nsettle 3000\ntap 540 1286\nsettle 5000\nquit"
             ${S}/permission-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.permission)
      # The location, asked by an application in its window (location-demo, the simulated source): the dialog of the
      # permission controller with its "Precise" and "Approximate" pictures. "While using the app" gives the position as
      # measured (green window), "Approximate" first a position made approximate to 2 km (orange), "Don't allow" none
      # (red). The position itself is only shown in the window. Before that it tries to give itself the permission through
      # the service of the probes ("aa.launcher"), which refuses.
      aa_e2e(process-location-window CODE 0 MATCH "permission prise sans l'utilisateur : refusé\n(.*\n)*position précise reçue"
        FRAME 1080x1920 "540,28,#1A1B20" "540,1000,#00A000" "300,1420,#00A000" "20,1800,#00A000"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nwait-pixel 200 1220 #4C5E8B 60000\nsettle 1000\ntap 540 1220\nwait-pixel 540 1000 #00A000 60000\nwait-pixel 20 1800 #00A000 5000\nquit"
             ${S}/location-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.location)
      aa_e2e(process-location-window-approximate CODE 0 MATCH "permission prise sans l'utilisateur : refusé\n(.*\n)*position approchée reçue"
        FRAME 1080x1920 "540,28,#1A1B20" "540,1000,#E08000" "300,1420,#E08000" "20,1800,#E08000"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nwait-pixel 200 1220 #4C5E8B 60000\nsettle 1000\ntap 700 760\nwait-pixel 700 1075 #B9CBFF 60000\nsettle 1000\ntap 540 1220\nwait-pixel 540 1000 #E08000 60000\nwait-pixel 20 1800 #E08000 5000\nquit"
             ${S}/location-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.location)
      aa_e2e(process-location-window-refused CODE 0 MATCH "permission prise sans l'utilisateur : refusé\n(.*\n)*position refusée"
        FRAME 1080x1920 "540,28,#1A1B20" "540,1000,#C00000" "300,1420,#C00000" "20,1800,#C00000"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nwait-pixel 200 1220 #4C5E8B 60000\nsettle 1000\ntap 540 1513\nwait-pixel 540 1000 #C00000 60000\nwait-pixel 20 1800 #C00000 5000\nquit"
             ${S}/location-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.location)
      set_tests_properties(e2e-process-location-window e2e-process-location-window-approximate
        e2e-process-location-window-refused PROPERTIES ENVIRONMENT "AA_HOST_LOCATION=48.8584,2.2945,5,35")
      # ... and goes away after LENGTH_SHORT (2 s, 333 ms more for a text toast): its window and
      # layer are removed, the display shows the activity alone again.
      aa_e2e(process-toast-end CODE 0 GOLDEN process-toast-end.txt
        FRAME 1080x1920 "540,28,#1A1B20" "124,248,#7B7D86" "505,1741,#EDEDF6" "561,1737,#EDEDF6"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --trace-input
             --input "after-frames 1\nsettle 1500\ntap 540 332\nsettle 1000\ntap 540 332\nsettle 1000\ntap 540 332\nsettle 4000\nquit"
             ${S}/basic-activity.apk aa.host.ProcessLauncher com.anyandroid.samples.basic)
      # J10: an application of the GSI, AOSP's DeskClock, extracted from the system image when
      # the tests run (never kept in the repository), started by the real ActivityThread up to
      # the activity in the foreground. Probes: the window's background (indigo 900), the red
      # floating button and the white globe of its icon, the selected tab's indicator, the stem
      # and the inside of the "C" of CLOCK, the top of the clock icon's ring, a dot of the
      # overflow menu and the gap below it (VectorDrawable icons). The time and the date
      # change, they are not probed.
      add_test(NAME e2e-gsi-apps COMMAND ${CLI} image cat ${AA_SYSTEM_IMAGE}
               /system/product/app/DeskClock/DeskClock.apk --output ${CMAKE_CURRENT_BINARY_DIR}/gsi/DeskClock.apk)
      set_tests_properties(e2e-gsi-apps PROPERTIES FIXTURES_SETUP gsi-apps)
      file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/gsi)
      # J10: the second application of the GSI, AOSP's Calendar (Kotlin), at a fixed instant
      # (--wall-clock: Wednesday March 4, 2026, 10:30 UTC, the device's time zone) so that the
      # days shown do not depend on the run. Week view by default: probes in the title bar and a
      # stroke of "March 2026", Sunday 1 greyed as past, Wednesday 4 greyed above the current
      # time line and white below it, the line itself, Thursday 5 white.
      add_test(NAME e2e-gsi-calendar COMMAND ${CLI} image cat ${AA_SYSTEM_IMAGE}
               /system/product/app/Calendar/Calendar.apk --output ${CMAKE_CURRENT_BINARY_DIR}/gsi/Calendar.apk)
      set_tests_properties(e2e-gsi-calendar PROPERTIES FIXTURES_SETUP gsi-apps)
      set(calendar ${CMAKE_CURRENT_BINARY_DIR}/gsi/Calendar.apk aa.host.ProcessLauncher com.android.calendar)
      # J3: applications of the GSI whose data is in the provider of another system package,
      # here run in the application's process (ActivityService.systemProvider): ContactsProvider
      # for Contacts and Dialer, with its own uid, data directory and Application (calls to the
      # services carry its uid: Binder.getCallingUid from the Java stack).
      foreach(app Contacts Dialer)
        add_test(NAME e2e-gsi-${app} COMMAND ${CLI} image cat ${AA_SYSTEM_IMAGE}
                 /system/product/priv-app/${app}/${app}.apk --output ${CMAKE_CURRENT_BINARY_DIR}/gsi/${app}.apk)
        set_tests_properties(e2e-gsi-${app} PROPERTIES FIXTURES_SETUP gsi-apps)
      endforeach()
      # Contacts on its ContactsProvider (created in the process, its database made by its
      # ContactsDatabaseHelper, PHONEBOOK collation): the empty list. Probes: the blue toolbar
      # and a line of its menu icon, the grey disc of the empty state's book, a stroke of "Your
      # contacts list is empty", the background, and the pink floating button with its white "+".
      aa_e2e(process-contacts CODE 0 MATCH "activité au premier plan"
        FRAME 1080x1920 "600,70,#2A56C6" "73,60,#FFFFFF" "540,600,#E0E0E0" "276,1093,#6E6E6E" "700,1500,#EFEFEF"
              "930,1805,#F50057" "964,1805,#FFFFFF"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 4000\nquit"
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/Contacts.apk aa.host.ProcessLauncher com.android.contacts)
      set_tests_properties(e2e-process-contacts PROPERTIES FIXTURES_REQUIRED gsi-apps)
      # J3, an activity of another application: Contacts' "+" opens its editor, which asks for
      # android.provider.action.SET_DEFAULT_ACCOUNT, an exported activity of Settings: resolved
      # among the system's packages, it runs in Settings' own process (ADR-012 M2d: started with
      # its APK and uid android.uid.system; the wait covers that start). "Device only" is chosen
      # there. Probes: the back button,
      # a stroke of the "Where to save contacts" header, the card, the radio button selected
      # (its center filled), the page.
      aa_e2e(process-contacts-default-account CODE 0 MATCH "activité au premier plan"
        FRAME 1080x1920 "115,35,#E1E2ED" "70,411,#4C5E8B" "540,480,#FAF8FE" "113,578,#4C5E8B" "136,578,#4C5E8B"
              "540,1200,#EDEDF6"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 4000\ntap 930 1805\nsleep 15000\nsettle 8000\ntap 540 578\nsettle 6000\nquit"
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/Contacts.apk aa.host.ProcessLauncher com.android.contacts)
      set_tests_properties(e2e-process-contacts-default-account PROPERTIES FIXTURES_REQUIRED gsi-apps)
      # Dialer (its FileProvider read through resolveContentProvider, ContactsProvider in the
      # process): the favorites tab. Probes: the blue bar and the white search field, the
      # background, the selected star of Favorites, the pink dial pad button.
      aa_e2e(process-dialer CODE 0 MATCH "activité au premier plan"
        FRAME 1080x1920 "540,10,#2A56C6" "540,85,#FFFFFF" "540,1000,#FAFAFA" "179,1823,#2A56C6" "964,1690,#F50057"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 4000\nquit"
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/Dialer.apk aa.host.ProcessLauncher com.android.dialer)
      set_tests_properties(e2e-process-dialer PROPERTIES FIXTURES_REQUIRED gsi-apps)
      add_test(NAME e2e-gsi-messaging COMMAND ${CLI} image cat ${AA_SYSTEM_IMAGE}
               /system/product/app/messaging/messaging.apk --output ${CMAKE_CURRENT_BINARY_DIR}/gsi/messaging.apk)
      add_test(NAME e2e-gsi-DocumentsUI COMMAND ${CLI} image cat ${AA_SYSTEM_IMAGE}
               /system/priv-app/DocumentsUI/DocumentsUI.apk --output ${CMAKE_CURRENT_BINARY_DIR}/gsi/DocumentsUI.apk)
      set_tests_properties(e2e-gsi-messaging e2e-gsi-DocumentsUI PROPERTIES FIXTURES_SETUP gsi-apps)
      # Messaging on TelephonyProvider (android.uid.phone, run in the process), "telephony.registry"
      # of a device without telephony: the conversation list. Probes: the green toolbar and a dot of
      # its menu, the two grey placeholder discs, the green floating button and its "+". The text
      # under them changes once loading ends and is not probed.
      aa_e2e(process-messaging CODE 0 MATCH "activité au premier plan"
        FRAME 1080x1920 "500,70,#689F38" "1022,74,#FFFFFF" "307,870,#D4D4D4" "307,1048,#E8E8E8" "930,1805,#689F38"
              "964,1805,#FFFFFF"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 6000\nquit"
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/messaging.apk aa.host.ProcessLauncher com.android.messaging)
      set_tests_properties(e2e-process-messaging PROPERTIES FIXTURES_REQUIRED gsi-apps)
      # G5, ADR-010: the WebView over WebView2, with its loader (AA_WEBVIEW2_LOADER, outside the
      # repository: tools/fetch-android-inputs.sh --webview2). Browser2, AOSP's WebView browser
      # of the GSI, opens a local page (launch intent's data, no network). Page: the script ran
      # ("JS 3", not "Bonjour"), the page at the device's density under Browser2's own bar.
      # Probes: the title bar, the URL field, the page's background, strokes of "JS 3".
      if(AA_WEBVIEW2_LOADER)
        add_test(NAME e2e-gsi-Browser2 COMMAND ${CLI} image cat ${AA_SYSTEM_IMAGE}
                 /system/product/app/Browser2/Browser2.apk --output ${CMAKE_CURRENT_BINARY_DIR}/gsi/Browser2.apk)
        set_tests_properties(e2e-gsi-Browser2 PROPERTIES FIXTURES_SETUP gsi-apps)
        set(browser2 ${CMAKE_CURRENT_BINARY_DIR}/gsi/Browser2.apk aa.host.ProcessLauncher org.chromium.webview_shell)
        aa_e2e(process-webview-page CODE 0 MATCH "WebView : WebView2 [0-9.]+"
          FRAME 1080x1920 "540,30,#8F8E8F" "540,120,#FFFFFF" "540,1000,#123456" "600,320,#123456" "150,300,#FFFFFF"
                "330,310,#FFFFFF"
          ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               --input "after-frames 1\nsettle 6000\nquit" ${browser2}
               --data "data:text/html,<body style='margin:0%3Bbackground:%23123456%3Bcolor:white%3Bfont-size:40px'><h1 id=t>Bonjour</h1><script>t.textContent='JS '+(1+2)</script></body>")
        # Input: a tap focuses the field, the typed text and DEL go to it, a tap on OK runs its
        # onclick (title, background, console.log reported). The waits leave Chromium's renderer
        # time to focus the field (settle only waits for the Android side) under ctest -j. Probes: the field with "abc 4"
        # (the "2" erased), "OK", "[abc 4]", the green background.
        aa_e2e(process-webview-input CODE 0 MATCH "WebView : console log : clic 2"
          FRAME 1080x1920 "540,1000,#336633" "900,250,#336633" "600,240,#FFFFFF" "60,245,#000000" "245,240,#FFFFFF"
                "110,350,#000000" "100,600,#000000" "230,610,#000000"
          ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               --input "after-frames 1\nsettle 5000\ntap 200 230\nsettle 4000\ntext abc 42\nsettle 2500\nkey DEL\nsettle 1500\ntap 60 320\nsettle 3000\nquit"
               ${browser2}
               --data "data:text/html,<body style='margin:0%3Bfont-size:30px'><input id=i style='font-size:30px%3Bwidth:300px%3Bdisplay:block'><button style='font-size:30px%3Bdisplay:block' onclick='t.textContent=\"[\"+i.value+\"]\"%3Bdocument.body.style.background=\"%23336633\"%3Bconsole.log(\"clic\",1+1)'>OK</button><h1 id=t>vide</h1></body>")
        # The PC's input method in a page: what its script hears of a text composed, converted and given for good, of one
        # given for good at once, and of one given up.
        aa_e2e(process-webview-input-method CODE 0 GOLDEN process-webview-input-method.txt
          IGNORE "(WebView : WebView2|cycle : |activité au|tâche passée|processus attaché|application)"
          ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               --input "after-frames 1\nsettle 5000\ntap 200 230\nsleep 4000\ncompose に\nsleep 1500\ncompose 日^本\nsleep 1500\ncommit 日本\nsleep 1500\ncommit é😀\nsleep 1500\ncompose x\nsleep 1500\ncompose\nsleep 2500\nquit"
               ${browser2}
               --data "data:text/html,<body style='margin:0'><input id=i style='font-size:30px%3Bwidth:300px%3Bdisplay:block'><script>for(const t of ['compositionstart','compositionupdate','compositionend','input'])i.addEventListener(t,e=>console.log(t+' '+e.data+' ('+i.value+')'))</script></body>")
        # The PC's mouse on a page: it hovers, the wheel scrolls (64 pixels of the page for a notch, as Android's WebView),
        # the right button asks for the page's menu; then two fingers, one lifted after the other. The waits are those above.
        aa_e2e(process-webview-mouse CODE 0
          MATCH "WebView : console log : survol 205\n.*WebView : console log : bas 192\n.*WebView : console log : menu 205 bouton 2\n.*WebView : console log : doigts 2\n.*WebView : console log : reste 1\n.*WebView : console log : reste 0\n"
          ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               --input "after-frames 1\nsettle 5000\nmouse 540 1000\nsettle 1500\nwheel 540 1000 -3\nsettle 2000\nmouse 540 1000 right\nmouse 540 1000\nsettle 1500\npinch 540 1000 300 600\nsettle 2000\nquit"
               ${browser2}
               --data "data:text/html,<meta name=viewport content='width=device-width'><body style='margin:0%3Bheight:6000px%3Bbackground:%23336633'><script>let s=0%3Bconst l=(...a)=>console.log(...a)%3Bonmousemove=e=>{if(!s++)l('survol',e.clientX)}%3Bonscroll=()=>{if(Math.round(scrollY)==192)l('bas',192)}%3Boncontextmenu=e=>l('menu',e.clientX,'bouton',e.button)%3Bontouchstart=e=>{if(e.touches.length>1)l('doigts',e.touches.length)}%3Bontouchend=e=>l('reste',e.touches.length)</script></body>")
        # Before the first WebView: the suffix of the data directory is accepted, then refused.
        aa_e2e(process-webview-setup CODE 0
          MATCH "suffixe accepté, agent true, fournisseur HostFactoryProvider, ensuite Can't set data directory suffix: WebView already initialized ; Can't disable WebView: WebView already initialized"
          ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${S}/basic-activity.apk aa.host.ProcessLauncher com.anyandroid.samples.basic --probe aa.host.WebViewSetupProbe)
        # What a page keeps on the device: WebStorage's usage and quota, an origin cleared, then all of them (the cookie
        # stays); postVisualStateCallback; a download told to the DownloadListener; the provider's other objects.
        aa_e2e(process-webview-storage CODE 0
          MATCH "page : origine : \"https://exemple.test\"\npage : rempli : 1, localStorage 1, cookie \"c=1\"\npage : prête à dessiner : 7\npage : espace pris : true\npage : espace permis : true\npage : origines : {}\npage : autre origine effacée : localStorage 1, true\npage : tout effacé : localStorage 0, bases 0, espace rendu true, cookie \"c=1\"\npage : téléchargement : data:application/octet-stream.base64,AAECAw==, application/octet-stream, agent de la page true\npage : identifiants : \\[nom, secret\\] true, puis null, formulaires false\npage : position : \\[https://exemple.test/\\], false\npage : service workers : -1 true false, trace false"
          ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${S}/basic-activity.apk aa.host.ProcessLauncher com.anyandroid.samples.basic --probe aa.host.WebStorageProbe)
        # androidx.webkit (SupportLibrary), reached as WebViewCompat does by an application that carries its interfaces:
        # message listeners by origin, in the page and in a frame of another origin, answers to the right document alone,
        # a message forged by a page refused, scripts at the start of the documents.
        aa_e2e(process-webview-support CODE 0
          MATCH "page : fonctions : \\[WEB_MESSAGE_LISTENER, DOCUMENT_START_SCRIPT:1\\]\npage : refus : jsObjectName canal was already added. . allowedOriginRules exemple.test is invalid . allowedOriginRules https://\\* is invalid . allowedOriginRules https://a.\\*.test is invalid . jsObjectName shouldn't be null or empty string\npage : au début : \"1 object undefined undefined undefined\"\npage : message : « un « texte »\n2 » de http://127.0.0.1:PORT, principale true, vue true, ports 0\npage : réponse : \"réponse .\"1.\"[|]réponse .\"1.\"\"\npage : second : « encore » de http://127.0.0.1:PORT, principale true, vue true, ports 0\npage : même page : true\npage : autre type : \"TypeError\"\npage : origine refusée : true\npage : cadre : « 1 undefined 1 » de http://localhost:PORT, principale false, vue true, ports 0\npage : réponse du cadre : « reçu au cadre » de http://localhost:PORT, principale false, vue true, ports 0\npage : page principale : \"réponse .\"1.\"[|]undefined\"\npage : page suivante : \" object undefined undefined undefined\"\npage : message de b : « page b » de http://127.0.0.1:PORT, principale true, vue true, ports 0\npage : réponses : \"à b\""
          ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${S}/webkit-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.webkit --probe aa.host.WebSupportProbe)
        # A page printed as Android's guide says: a WebView never shown, whose adapter goes to PrintManager and its dialog. The
        # colours waited for are those of process-print.
        aa_e2e(process-webview-print CODE 0 REJECT "plantage : "
          MATCH "imprimante Bureau : page 1 : #0000FF au coin, #0000FF en haut, #0000FF en bas.*page 2 : #009900 au coin, #009900 en haut, #009900 en bas.*« Page », 2 page.s., Letter, 800 x 1050 points, couleur, 1 exemplaire.*impression : terminé"
          ARGS ${to_print} --input "after-frames 1\nwait-pixel 540 970 #0000FF 240000\ntap 350 75\nwait-pixel 540 480 #F1F0F6 120000\nsleep 1000\ntap 280 75\nwait-pixel 745 1837 #F1F0F6 60000\nsleep 1000\nwait-pixel 922 1800 #4C5E8B 60000\ntap 922 1837\nsleep 240000\nquit"
               ${S}/basic-activity.apk aa.host.ProcessLauncher com.anyandroid.samples.basic --probe aa.host.WebPrintProbe)
        set_tests_properties(e2e-process-webview-print PROPERTIES
          ENVIRONMENT "AA_WEBVIEW2_LOADER=${AA_WEBVIEW2_LOADER};AA_HOST_PRINTERS=Bureau Couloir:gray")
        # navigator.geolocation: the application answers for the origin, LocationManager gives the position (WebGeolocation).
        aa_e2e(process-webview-location CODE 0 GOLDEN process-webview-location.txt IGNORE "WebView : WebView2" UNORDERED "(cycle : |activité au|tâche passée)"
          ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               ${S}/platform-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.platform --probe aa.host.WebGeolocationProbe)
        set_tests_properties(e2e-process-webview-location PROPERTIES
          ENVIRONMENT "AA_WEBVIEW2_LOADER=${AA_WEBVIEW2_LOADER};AA_HOST_LOCATION=48.8584,2.2945,5,35")
        set_tests_properties(e2e-process-webview-setup e2e-process-webview-storage e2e-process-webview-support
          PROPERTIES ENVIRONMENT "AA_WEBVIEW2_LOADER=${AA_WEBVIEW2_LOADER}")
        set_tests_properties(e2e-process-webview-page e2e-process-webview-input e2e-process-webview-mouse
          e2e-process-webview-input-method PROPERTIES
          FIXTURES_REQUIRED gsi-apps ENVIRONMENT "AA_WEBVIEW2_LOADER=${AA_WEBVIEW2_LOADER}")
        # ADR-011 P4: on a device with the WebView, the provider of the ":remote" process asks
        # WebView.getCurrentWebViewPackage, answered by the "webviewupdate" service of the first
        # process (WebViewUpdateServiceImpl2: the image's provider from config_webview_packages).
        aa_e2e(process-bind-webview CODE 0 MATCH "curseur distant : webview = com\\.android\\.webview"
          ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
               --input "after-frames 1\nsettle 1500\nsleep 30000\nquit"
               ${S}/bind-demo.apk aa.host.ProcessLauncher com.anyandroid.samples.bind)
        set_tests_properties(e2e-process-bind-webview PROPERTIES
          ENVIRONMENT "AA_WEBVIEW2_LOADER=${AA_WEBVIEW2_LOADER}")
      endif()
      # Messaging, usage: "+" opens ConversationActivity on the contact picker (its empty-state
      # image decoded by BitmapFactory.nativeDecodeAsset). The picker opens on FREQUENTS and goes to
      # ALL CONTACTS once the contacts provider, in two processes this starts, says there is none:
      # under a second later on a free machine, up to ten on a loaded one. The caret of the "To"
      # field blinks, so the script waits for that page's pixels, not for a still screen. Probes: the toolbar, the
      # field's underline, ALL CONTACTS selected (its white indicator, FREQUENTS without one),
      # the image (grey frame, white mountain, light grey second bubble), the white page, the
      # dialpad button.
      aa_e2e(process-messaging-new CODE 0 MATCH "activité au premier plan"
        FRAME 1080x1920 "500,150,#689F38" "540,126,#C6DBB4" "700,290,#FFFFFF" "300,290,#689F38" "380,950,#C6C6C6"
              "490,1020,#FFFFFF" "650,1150,#D8D8D8" "540,1500,#FFFFFF" "1013,48,#FFFFFF"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 6000\ntap 930 1805\nwait-pixel 700 290 #FFFFFF 90000\nwait-pixel 300 290 #689F38 90000\nwait-pixel 650 1150 #D8D8D8 90000\nsleep 2000\nquit"
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/messaging.apk aa.host.ProcessLauncher com.android.messaging)
      set_tests_properties(e2e-process-messaging-new PROPERTIES FIXTURES_REQUIRED gsi-apps)
      # DocumentsUI: LauncherActivity (getAppTasks) then FilesActivity on the DocumentsProviders of the other packages, that
      # PackageManager.queryIntentContentProviders finds (DownloadProvider, MediaProvider, an APEX's, ExternalStorageProvider on the
      # volumes of the "mount" service), each in its process, with the "overlay" service and FileObserver on the emulated inotify.
      # It opens on the Downloads; then the menu of its places. Probes: the icons of Images, Audio, Documents, of the Downloads,
      # selected, and of the storage of the device, the line above it, the veil over the rest.
      aa_e2e(process-documentsui CODE 0 MATCH "activité au premier plan" REJECT "plantage : "
        FRAME 1080x1920 "95,350,#5D5F68" "75,645,#5D5F68" "80,800,#5D5F68" "95,945,#1E88E5" "400,920,#E3F2FD" "367,1062,#E3E3E4" "80,1150,#5D5F68" "650,1500,#FFFFFF" "900,1500,#666666"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nwait-pixel 73 63 #5D5F68 240000\nsettle 4000\ntap 73 63\nwait-pixel 80 1150 #5D5F68 60000\nsleep 1500\nquit"
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/DocumentsUI.apk aa.host.ProcessLauncher com.android.documentsui)
      set_tests_properties(e2e-process-documentsui PROPERTIES FIXTURES_REQUIRED gsi-apps RUN_SERIAL TRUE)
      # What process-print-pdf saved, read through ExternalStorageProvider, the device restarted. PrintSpooler writes the size of the
      # paper in whole points (841.68 is 841).
      aa_e2e(process-print-pdf-read CODE 0 DATA_OF process-print-pdf REJECT "plantage : "
        MATCH "enregistré : 2 pages.*enregistré : page 1, 841 x 595, #FF0000FF.*enregistré : page 2, 841 x 595, #FF009900"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/DocumentsUI.apk aa.host.ProcessLauncher com.android.documentsui --probe aa.host.SavedPdfProbe)
      set_tests_properties(e2e-process-print-pdf-read PROPERTIES FIXTURES_REQUIRED "gsi-apps;printed-pdf")
      add_test(NAME e2e-gsi-Settings COMMAND ${CLI} image cat ${AA_SYSTEM_IMAGE}
               /system/system_ext/priv-app/Settings/Settings.apk --output ${CMAKE_CURRENT_BINARY_DIR}/gsi/Settings.apk)
      set_tests_properties(e2e-gsi-Settings PROPERTIES FIXTURES_SETUP gsi-apps)
      # Settings (its home screen, TopLevelSettings): needs invoke-virtual to dispatch to overrides
      # only (a private updatePreferences of RoundCornerPreferenceAdapter must not replace
      # PreferenceGroupAdapter's during its constructor) and the read-only "do not disturb" of
      # NotificationService (ZenModeHelper's default configuration). Probes: the page background,
      # the white search field, the Wi-Fi tile and icon of "Network & internet", a stroke of its
      # "N", the card, the bell of "Notifications" and the disc of "Modes".
      aa_e2e(process-settings CODE 0 MATCH "activité au premier plan"
        FRAME 1080x1920 "540,250,#EDEDF6" "600,118,#FFFFFF" "110,365,#BDE9FF" "136,395,#004D68" "225,357,#30323A"
              "700,380,#FAF8FE" "136,1004,#8D0053" "160,1400,#8D0053"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 6000\nquit"
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/Settings.apk aa.host.ProcessLauncher com.android.settings)
      set_tests_properties(e2e-process-settings PROPERTIES FIXTURES_REQUIRED gsi-apps)
      # Its list of applications is made with Jetpack Compose, whose text fields know nothing but their input connection: a
      # text given for good by the PC's input method ("Sé"), then one being composed, underlined, with the caret inside. The
      # caret of a field blinks: no `settle` there. Probes: the underline, none under "é", and "No matching apps".
      aa_e2e(process-settings-compose-field CODE 0 MATCH "cycle : spa\\.SpaActivity\\.onResume"
        ERROR_MATCH "méthode d'entrée : éditeur, curseur 322,[0-9]+ 322,[0-9]+ . 279,[0-9]+ 322,[0-9]+ . 322,[0-9]+ 364,[0-9]+"
        FRAME 1080x1920 "300,96,#30323A" "345,96,#30323A" "268,96,#EDEDF6" "540,925,#30323A"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 8000\ntap 880 74\nsleep 4000\ncommit Sé\nsleep 2000\ncompose 花^子\nsleep 3000\nquit"
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/Settings.apk aa.host.ProcessLauncher com.android.settings
             --action android.settings.MANAGE_ALL_APPLICATIONS_SETTINGS)
      set_tests_properties(e2e-process-settings-compose-field PROPERTIES FIXTURES_REQUIRED gsi-apps)
      # Its Location screen, and the location switched off there: the knob of "Use location" goes left and grey, and the list
      # of recent accesses goes away ("App location permissions" takes its place, "Location is off").
      aa_e2e(process-settings-location CODE 0 MATCH "cycle : Settings.LocationSettingsActivity.onResume"
        FRAME 1080x1920 "60,285,#B9CBFF" "860,285,#787A84" "700,590,#FAF8FE" "540,1000,#EDEDF6" "540,1800,#EDEDF6"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nwait-pixel 860 285 #4C5E8B 60000\nsettle 3000\ntap 540 285\nwait-pixel 860 285 #787A84 60000\nsettle 2000\nquit"
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/Settings.apk aa.host.ProcessLauncher com.android.settings
             --action android.settings.LOCATION_SOURCE_SETTINGS)
      set_tests_properties(e2e-process-settings-location PROPERTIES FIXTURES_REQUIRED gsi-apps
        ENVIRONMENT "AA_HOST_LOCATION=48.8584,2.2945,5,35")
      aa_e2e(process-package-facts-system CODE 0
        MATCH "chargeur d'une session : null\nchargeur demandé : type 1, lieu"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/Settings.apk aa.host.ProcessLauncher com.android.settings
             --probe aa.host.PackageFactsProbe)
      set_tests_properties(e2e-process-package-facts-system PROPERTIES FIXTURES_REQUIRED gsi-apps)
      aa_e2e(process-watchers-system CODE 0
        MATCH "navigateur : null, de l'utilisateur 10 : null\nsuivre les rôles : null\nne plus les suivre : null\nsuivre la protection avancée : null\nprévenu : onAdvancedProtectionChanged false"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/Settings.apk aa.host.ProcessLauncher com.android.settings
             --probe aa.host.WatchersProbe)
      set_tests_properties(e2e-process-watchers-system PROPERTIES FIXTURES_REQUIRED gsi-apps)
      aa_e2e(process-device-answers-system CODE 0 
        MATCH "nommé com.android.settings, actif true(.|\n)*de deux autres : 2 fois UidHealthStats, 0 mesure(.|\n)*trafic de l'appareil : 0 octets(.|\n)*de l'utilisateur 10 : 0(.|\n)*réserver à tout prix : true\nquota de cache d'une autre : 0"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/Settings.apk aa.host.ProcessLauncher com.android.settings
             --probe aa.host.DeviceAnswersProbe)
      set_tests_properties(e2e-process-device-answers-system PROPERTIES FIXTURES_REQUIRED gsi-apps)
      # (The location being on, its home page also asks the permission controller which applications have it.)
      aa_e2e(process-time-system CODE 0 GOLDEN process-time-system.txt
        IGNORE "processus attaché : com.android.permissioncontroller"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --timezone Europe/Paris
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/Settings.apk aa.host.ProcessLauncher com.android.settings
             --probe aa.host.TimeProbe)
      set_tests_properties(e2e-process-time-system PROPERTIES FIXTURES_REQUIRED gsi-apps)
      aa_e2e(process-recovery CODE 0 GOLDEN process-recovery.txt
        IGNORE "processus attaché : com.android.permissioncontroller"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${recovery_push}
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/Settings.apk aa.host.ProcessLauncher com.android.settings
             --probe aa.host.RecoveryProbe)
      set_tests_properties(e2e-process-recovery PROPERTIES FIXTURES_REQUIRED gsi-apps)
      # A PIN typed in a screen of the system (LockPatternUtils): refused to Settings, which may ask, and nothing is asked of the
      # person; an application is not answered at all.
      aa_e2e(process-hello-typed CODE 0 REJECT "accepté|échec|sans réponse|choisi : true"
        MATCH "hello : code : genre 3\nhello : un code, vérifié : refusé\nhello : un code, pour un jeton : refusé\nhello : un code, pour un profil : refusé\nhello : un code, choisi : false\nhello : rien, vérifié : refusé\nhello : rien, pour un jeton : refusé\nhello : rien, pour un profil : refusé\nhello : rien, choisi : false\nhello : poignée : refusé\nhello : après : genre 3, dernière fois -1"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/Settings.apk aa.host.ProcessLauncher com.android.settings
             --probe "aa.host.HelloProbe$Typed")
      set_tests_properties(e2e-process-hello-typed PROPERTIES FIXTURES_REQUIRED gsi-apps ENVIRONMENT "AA_HOST_HELLO=ok,ok,ok,ok")
      # Settings runs as android.uid.system (its sharedUserId), as on a phone. A tap on Display
      # opens SubSettings with DisplaySettings: the "lock_settings" (no screen lock),
      # "color_display" (no color management), "device_policy" (no admin) and
      # "network_management" (no netd) services, and UserManager.getProfiles. Probes: the back
      # button and its arrow, a stroke of the title "Display", of the "Brightness" header, a
      # card, the Dark theme switch (off: track, thumb) and its divider.
      aa_e2e(process-settings-display CODE 0 MATCH "activité au premier plan"
        FRAME 1080x1920 "115,35,#E1E2ED" "115,73,#5D5F68" "250,73,#30323A" "70,237,#4C5E8B" "540,380,#FAF8FE"
              "965,1255,#E1E2ED" "900,1240,#787A84" "826,1255,#787A84"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 6000\ntap 400 1595\nsettle 8000\nquit"
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/Settings.apk aa.host.ProcessLauncher com.android.settings)
      set_tests_properties(e2e-process-settings-display PROPERTIES FIXTURES_REQUIRED gsi-apps)
      # The "netpolicy" service from Settings (android.uid.system): "Data Saver" opened by its action
      # reads getRestrictBackground (off) and the uids allowed (getUidsWithPolicy; its app list asks
      # PackageManager.getInstalledModules: the image's module metadata declares none); a tap on
      # "Use Data Saver" calls setRestrictBackground(true), accepted for the system uid, and the
      # switch, read again, is on. Probes: the switch's track (accent colour) and its thumb.
      aa_e2e(process-settings-data-saver CODE 0 MATCH "service : NetworkPolicyService.setRestrictBackground"
        FRAME 1080x1920 "880,283,#4C5E8B" "940,283,#F9F8FF"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --trace-services --input "after-frames 1\nsettle 6000\ntap 915 283\nsettle 6000\nquit"
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/Settings.apk aa.host.ProcessLauncher com.android.settings
             --action android.settings.DATA_SAVER_SETTINGS)
      set_tests_properties(e2e-process-settings-data-saver PROPERTIES FIXTURES_REQUIRED gsi-apps)
      aa_e2e(process-calendar CODE 0
        FRAME 1080x1920 "700,60,#DDDDDD" "52,66,#666666" "130,1000,#DDDDDD" "570,450,#DDDDDD" "570,497,#333333"
              "570,1000,#FFFFFF" "900,1000,#FFFFFF"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --wall-clock 2026-03-04T10:30:00Z --input "after-frames 1\nsettle 3000\nquit" ${calendar})
      set_tests_properties(e2e-process-calendar PROPERTIES FIXTURES_REQUIRED gsi-apps)
      # J10, usage: the title opens the view menu (Day, Week, Month, a Spinner's dropdown);
      # "Month" shows March 2026: probes in today's cell (white) and its bold "4", the cell of
      # Thursday 5 (grey), a cell of April (darker grey) and a stroke of its "11".
      aa_e2e(process-calendar-month CODE 0
        FRAME 1080x1920 "540,300,#FFFFFF" "592,210,#333333" "690,300,#EEEEEE" "540,1500,#E5E5E5" "1060,1700,#999999"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --wall-clock 2026-03-04T10:30:00Z
             --input "after-frames 1\nsettle 3000\ntap 250 65\nsettle 2000\ntap 130 460\nsettle 3000\nquit" ${calendar})
      set_tests_properties(e2e-process-calendar-month PROPERTIES FIXTURES_REQUIRED gsi-apps)
      # J10, usage: an event created in Calendar's process. This Calendar (the Kotlin port of AOSP
      # 17) has no event editor, and draws no event: EventGeometry.computeEventRect casts an Int
      # to Float (ClassCastException, on a phone too). CalendarEventSetup inserts a local
      # calendar and a recurring event through the real CalendarProvider in the process, then
      # reads its expanded occurrence from Instances with the columns Calendar's widget reads.
      aa_e2e(process-calendar-event CODE 0
        MATCH "événement inséré : true, agenda true, relu : 0, 1772719200000, 1772722800000, Réunion, Salle 3, 1, 2461105, 2461105, -14776091, 0"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --wall-clock 2026-03-04T10:30:00Z ${calendar} --probe aa.host.CalendarEventSetup)
      set_tests_properties(e2e-process-calendar-event PROPERTIES FIXTURES_REQUIRED gsi-apps)
      # AOSP's Gallery2 of the image on two photos pushed to DCIM/Camera (tools/dev/test-photos.ps1:
      # four plain quarters each, EXIF data of a camera). MediaProvider scans the shared storage in
      # its own process, behind its FUSE daemon; Gallery2 reads MediaStore, decodes with
      # BitmapFactory then BitmapRegionDecoder and draws with OpenGL ES 2 on its own threads.
      # Album: the cover (the latest photo), then a tap opens the grid: the portrait photo first,
      # upright as its EXIF orientation asks, the landscape one below; its block of one-pixel
      # stripes is plain grey in the thumbnail.
      add_test(NAME e2e-gsi-Gallery2 COMMAND ${CLI} image cat ${AA_SYSTEM_IMAGE}
               /system/product/app/Gallery2/Gallery2.apk --output ${CMAKE_CURRENT_BINARY_DIR}/gsi/Gallery2.apk)
      set_tests_properties(e2e-gsi-Gallery2 PROPERTIES FIXTURES_SETUP gsi-apps)
      set(gallery ${CMAKE_CURRENT_BINARY_DIR}/gsi/Gallery2.apk aa.host.ProcessLauncher com.android.gallery3d)
      set(photos --push ${E}/data/media/photo-paysage.jpg=/sdcard/DCIM/Camera/photo-paysage.jpg
                 --push ${E}/data/media/photo-portrait.jpg=/sdcard/DCIM/Camera/photo-portrait.jpg)
      aa_e2e(process-gallery-album CODE 0
        FRAME 1080x1920 "430,690,#F67C01" "600,650,#7A1FA2" "650,690,#808080" "430,900,#5D4038" "650,900,#0098A6"
              "430,1130,#D32F2E" "650,1130,#398E3D" "430,1350,#1976D3" "650,1350,#FAC02E" "100,1000,#1A1A1A"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX} ${photos}
             --input "wait-pixel 330 830 #F67C01 120000\nsettle 800\ntap 540 1000\nwait-pixel 430 1130 #D32F2E 60000\nwait-pixel 430 690 #F67C01 60000\nsettle 1500\nquit"
             ${gallery})
      # A photo full screen, at its full resolution: the one-pixel stripes of the portrait photo are
      # black and white (BitmapRegionDecoder's tiles), grey in the reduced picture shown first. A
      # swipe goes to the landscape photo, another one back; a double tap zooms around the stripes.
      aa_e2e(process-gallery-photo CODE 0
        FRAME 1080x1920 "100,900,#F67C01" "540,300,#7A1FA2" "100,1500,#5D4038" "800,1500,#0098A6" "780,618,#FAFAFA"
              "780,620,#343434"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX} ${photos}
             --input "wait-pixel 330 830 #F67C01 120000\nsettle 800\ntap 540 1000\nwait-pixel 430 690 #F67C01 60000\nsettle 1500\ntap 430 690\nwait-pixel 780 618 #F1F1F1 60000\nwait-pixel 780 619 #2B2B2B 5000\nsettle 1000\nswipe 900 1400 150 1400 200\nwait-pixel 270 750 #D32F2E 60000\nwait-pixel 810 1200 #FAC02E 5000\nsettle 1000\nswipe 150 1400 900 1400 200\nwait-pixel 780 618 #F1F1F1 60000\nsettle 1000\ntap 780 618\nsleep 80\ntap 780 618\nwait-pixel 100 900 #F67C01 30000\nwait-pixel 780 618 #FAFAFA 60000\nsettle 1000\nquit"
             ${gallery})
      set_tests_properties(e2e-process-gallery-album e2e-process-gallery-photo PROPERTIES FIXTURES_REQUIRED gsi-apps)
      # J10, usage: a tap on the header "THU 5" of the week (DayView's GO_TO) shows that day:
      # "TOMORROW, THURSDAY / March 5, 2026" (a stroke of the first line and of the second), the
      # hours column, the day white throughout (no greyed past).
      aa_e2e(process-calendar-day CODE 0
        FRAME 1080x1920 "52,32,#666666" "60,75,#666666" "30,1000,#EEEEEE" "500,1000,#FFFFFF" "500,300,#FFFFFF"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --wall-clock 2026-03-04T10:30:00Z
             --input "after-frames 1\nsettle 3000\ntap 740 150\nsettle 3000\nquit" ${calendar})
      set_tests_properties(e2e-process-calendar-day PROPERTIES FIXTURES_REQUIRED gsi-apps)
      aa_e2e(process-deskclock CODE 0 MATCH "activité au premier plan"
        FRAME 1080x1920 "540,1000,#1A237E" "480,1805,#DA4336" "541,1805,#FFFFFF" "365,186,#FFFFFF" "319,139,#FFFFFF"
              "330,139,#1A237E" "364,40,#FFFFFF" "1022,55,#FFFFFF" "1022,63,#1A237E"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/DeskClock.apk aa.host.ProcessLauncher com.android.deskclock --until-resumed)
      set_tests_properties(e2e-process-deskclock PROPERTIES FIXTURES_REQUIRED gsi-apps)
      # J10, usage: a tap on the ALARM tab shows the alarm list, read by ClockProvider from its
      # SQLite database (the two default alarms, 8:30 and 9:00). Probes: the tab indicator under
      # ALARM and no longer under CLOCK, a stroke of the "8" of 8:30, the separators under each
      # alarm, the background below the list, and the first alarm's switch (off): the grey thumb,
      # the translucent track, the background right of it (9-patches in the device's byte order),
      # and the "+" of the floating button (a grey 1-bit PNG with tRNS) on its red disc.
      aa_e2e(process-deskclock-alarms CODE 0
        FRAME 1080x1920 "120,186,#FFFFFF" "365,186,#1A237E" "60,300,#B6B9D6" "300,547,#3D4592" "540,903,#3D4592"
              "540,1000,#1A237E" "950,322,#B9B9B9" "990,322,#5F65A5" "1030,322,#1A237E"
              "525,1805,#FFFFFF" "540,1790,#FFFFFF" "540,1820,#FFFFFF" "530,1795,#DA4336" "515,1805,#DA4336"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 2000\ntap 120 100\nsleep 20000\nsettle 3000\nquit"
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/DeskClock.apk aa.host.ProcessLauncher com.android.deskclock)
      set_tests_properties(e2e-process-deskclock-alarms PROPERTIES FIXTURES_REQUIRED gsi-apps)
      # J10, usage: a new alarm. A tap on "+" opens the TimePickerDialog of the framework; 7 on
      # the hours dial, 00 on the minutes dial, AM, then OK: DeskClock inserts the alarm in its
      # database, asks AlarmManager to wake it (a PendingIntent of the activity service) and
      # lists it first, switched on. Probes: the top bar of the "7" in white (an enabled alarm),
      # the red thumb and dark track of its switch, the 8:30 alarm moved down (its grey thumb),
      # the separator under a third alarm, the background below. The clock is fixed
      # (--wall-clock, 10:30 UTC): the 7:00 alarm is tomorrow's; within two hours of it DeskClock
      # adds a "Dismiss" row that moves what follows. The trace of the services
      # shows the pending intent created then handed to AlarmManager.set (other processes'
      # calls, MediaProvider's, may come in between). The waits cover the
      # dial's animations (hours to minutes), longer under ctest -j: a tap during one was lost;
      # a fixed pause after each tap too, MediaProvider starting in its own process meanwhile.
      aa_e2e(process-deskclock-new-alarm CODE 0
        MATCH "ActivityService.getIntentSenderWithFeature.*service : AlarmService.set"
        FRAME 1080x1920 "80,279,#FFFFFF" "1002,322,#D54135" "960,322,#542C68" "950,680,#B9B9B9"
              "300,1261,#3D4592" "540,1500,#1A237E" "540,1805,#FFFFFF" "515,1805,#DA4336"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --trace-services --wall-clock 2026-03-04T10:30:00Z
             --input "after-frames 1\nsettle 4000\ntap 120 100\nsleep 20000\nsettle 4000\ntap 540 1805\nsleep 2000\nsettle 4000\ntap 420 1233\nsleep 2000\nsettle 3500\ntap 540 793\nsleep 2000\nsettle 3500\ntap 795 533\nsleep 2000\nsettle 2500\ntap 800 1405\nsleep 2000\nsettle 4000\nquit"
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/DeskClock.apk aa.host.ProcessLauncher com.android.deskclock)
      set_tests_properties(e2e-process-deskclock-new-alarm PROPERTIES FIXTURES_REQUIRED gsi-apps)
      # J10, usage: the chevron of the 8:30 alarm unfolds it. Binding the ringtone line builds a
      # Ringtone, hence a MediaPlayer: without a media server its source is refused
      # (IOException) and the title is "Unknown", as on a device without ringtones. Probes: the
      # Repeat checkbox, the circle of Monday (set) and the background left of Sunday (not
      # set), the bell, the trash can, the lighter card and the list background below it, the
      # 9:00 alarm moved down (its grey thumb). MediaPlayer first asks the settings provider
      # for the cached alarm ringtone: the provider, attached with the system context, answers
      # as SettingsProvider.openFile does when nothing is cached (the log of the application).
      # The ringtone's title also asks MediaProvider, in its own process (ADR-012 M1 bis): the wait
      # covers its start under a loaded ctest.
      aa_e2e(process-deskclock-expand-alarm CODE 0
        ERROR_MATCH "FileNotFoundException: /data/system_de/0/ringtones/alarm_alert_cache: open failed: ENOENT"
        FRAME 1080x1920 "70,470,#FFFFFF" "220,590,#FFFFFF" "105,560,#2E3689" "75,736,#FFFFFF" "84,1022,#FFFFFF"
              "540,1050,#2E3689" "540,1150,#1A237E" "950,1265,#BABABA"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 2000\ntap 120 100\nsleep 20000\nsettle 3000\ntap 973 485\nsleep 15000\nsettle 3000\nquit"
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/DeskClock.apk aa.host.ProcessLauncher com.android.deskclock)
      set_tests_properties(e2e-process-deskclock-expand-alarm PROPERTIES FIXTURES_REQUIRED gsi-apps)
      # J10, usage: the stopwatch runs. STOPWATCH, then its start button; 2.5 s later (sleep:
      # a running stopwatch never lets the screen settle) the button shows pause, RESET and LAP
      # have appeared. The elapsed time depends on the speed of the run and is not probed.
      # Probes: the two bars of pause and the red between them, the stems of the R of RESET and
      # of the L of LAP, the dial.
      aa_e2e(process-deskclock-stopwatch CODE 0
        FRAME 1080x1920 "527,1805,#FFFFFF" "540,1805,#DA4336" "553,1805,#FFFFFF" "160,1795,#FFFFFF"
              "837,1795,#FFFFFF" "540,656,#FFFFFF" "540,1500,#1A237E"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 2000\ntap 852 100\nsettle 3000\ntap 540 1805\nsleep 2500\nquit"
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/DeskClock.apk aa.host.ProcessLauncher com.android.deskclock)
      set_tests_properties(e2e-process-deskclock-stopwatch PROPERTIES FIXTURES_REQUIRED gsi-apps)
      # J10, usage: a 30 s timer counts down. TIMER, 3 and 0 on the keypad, then start; 2.5 s
      # later the ring shows the elapsed part in red from the top (a few degrees, white
      # beyond), the button shows pause and DELETE has appeared. Probes: the ring left and right
      # of the top, at 9 and 3 o'clock, the pause bars, the stem of the D of DELETE.
      aa_e2e(process-deskclock-timer CODE 0
        FRAME 1080x1920 "500,648,#DA4336" "560,646,#FFFFFF" "247,940,#FFFFFF" "833,940,#FFFFFF"
              "527,1805,#FFFFFF" "540,1805,#DA4336" "553,1805,#FFFFFF" "152,1795,#FFFFFF"
        ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 2000\ntap 608 100\nsettle 3000\ntap 870 590\ntap 540 1530\nsettle 2000\ntap 540 1805\nsleep 2500\nquit"
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/DeskClock.apk aa.host.ProcessLauncher com.android.deskclock)
      set_tests_properties(e2e-process-deskclock-timer PROPERTIES FIXTURES_REQUIRED gsi-apps)
      # J10, usage: a 5 s timer expires. DeskClock asked AlarmManager to start its TimerService
      # at the end (PendingIntent.getService); the alarm service delivers it on time, the
      # pending intent starts the service (scheduleCreateService, scheduleServiceArgs), which
      # expires the timer, takes a wake lock and rings: its ringtone (res/raw, Ogg Vorbis 48 kHz
      # stereo, opened as a descriptor of the APK) plays in a loop on MediaPlayer, the summary
      # shows its track with frames rendered (how many depends on timing). Probes: the
      # white square of stop (the red between pause's bars otherwise), the D of DELETE; the ring
      # of an expired timer blinks, and the minus of the overtime only shows after a second
      # (later under a loaded parallel ctest): neither is probed. The
      # trace shows the wake lock then startForeground; the log shows the notification of the
      # foreground service posted on DeskClock's timer channel (not displayed: no status bar).
      # The audio summary counts the first process's sound: the application stays there
      # (--app-in-system-server, ADR-012 M2e).
      aa_e2e(process-deskclock-timer-expired CODE 0
        MATCH "service : PowerService.acquireWakeLock.*service : ActivityService.setServiceForeground.*sortie audio : piste [0-9]+ : 48000 Hz stéréo, [1-9][0-9]* trames lues, [1-9][0-9]* trames rendues"
        ERROR_MATCH "notification publiée 0[|]com.android.deskclock[|][0-9]+[|]null[|]10000 [(]canal TimerModelNotification, service au premier plan[)]"
        FRAME 1080x1920 "540,1805,#FFFFFF" "527,1805,#FFFFFF" "553,1805,#FFFFFF" "152,1795,#FFFFFF"
        ARGS exec --app-in-system-server --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE}
             --host-dex ${AA_HOST_DEX} --trace-services --audio-summary
             --input "after-frames 1\nsettle 2000\ntap 608 100\nsettle 3000\ntap 540 900\nsettle 2000\ntap 540 1805\nsleep 8000\nquit"
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/DeskClock.apk aa.host.ProcessLauncher com.android.deskclock)
      set_tests_properties(e2e-process-deskclock-timer-expired PROPERTIES FIXTURES_REQUIRED gsi-apps)
      # The same timer's notification shown by Windows (--host-notifications, as with --window):
      # a balloon of AnyAndroid's notification area icon, which Windows shows as a notification,
      # titled with the application's label (DeskClock's own views give no EXTRA_TITLE).
      # It really appears on the desktop running the test.
      aa_e2e(process-deskclock-windows-notification CODE 0
        ERROR_MATCH "notification Windows affichée : « Clock »"
        ARGS exec --app-in-system-server --host-notifications --bootclasspath ${AA_LIBCORE_DIR}
             --system-image ${AA_SYSTEM_IMAGE} --host-dex ${AA_HOST_DEX}
             --input "after-frames 1\nsettle 2000\ntap 608 100\nsettle 3000\ntap 540 900\nsettle 2000\ntap 540 1805\nsleep 8000\nquit"
             ${CMAKE_CURRENT_BINARY_DIR}/gsi/DeskClock.apk aa.host.ProcessLauncher com.android.deskclock)
      set_tests_properties(e2e-process-deskclock-windows-notification PROPERTIES FIXTURES_REQUIRED gsi-apps)
    endif()
    # G3 entry point: utility classes of the real framework.jar.
    aa_e2e(framework-demo CODE 0 GOLDEN framework-demo.txt
      ARGS exec --bootclasspath ${AA_LIBCORE_DIR} --system-image ${AA_SYSTEM_IMAGE}
           ${S}/framework-demo.apk com.anyandroid.samples.framework.Main)
  endif()
endif()

# Gap analysis on an app bundle (.apks) with a GMS-like profile.
aa_e2e(gaps-gms-profile CODE 0 GOLDEN gaps-gms-profile.txt
  ARGS gaps ${S}/gms-profile.apks --top 12)
aa_e2e(inspect-bundle CODE 0 MATCH "split config.x86_64|config.x86_64"
  ARGS inspect ${S}/gms-profile.apks --manifest)

# Malformed archives: clean diagnostics, never a crash.
aa_e2e(malformed-truncated CODE 2 ARGS inspect ${S}/malformed-truncated.apk)
aa_e2e(malformed-duplicate CODE 2 ARGS inspect ${S}/malformed-duplicate.apk)
aa_e2e(malformed-bomb CODE 2 ARGS inspect ${S}/malformed-bomb.apk)
aa_e2e(malformed-bad-crc CODE 0 MATCH "CRC invalide" ARGS inspect ${S}/malformed-bad-crc.apk)
aa_e2e(malformed-traversal CODE 0 MATCH "nom d'entrée dangereux" ARGS inspect ${S}/malformed-traversal.apk)
aa_e2e(malformed-bad-manifest CODE 0 MATCH "manifeste illisible" ARGS inspect ${S}/malformed-bad-manifest.apk)
aa_e2e(malformed-bad-dex CODE 0 MATCH "DEX_INVALID|classes.dex invalide" ARGS inspect ${S}/malformed-bad-dex.apk)
aa_e2e(malformed-bad-dex-run-refused CODE 4 ARGS run ${S}/malformed-bad-dex.apk --yes --headless)

# Fuzzing (fixed seeds, reproducible).
add_test(NAME fuzz-basic COMMAND aa_fuzz ${S}/basic-activity.apk 3000 1)
add_test(NAME fuzz-nav COMMAND aa_fuzz ${S}/two-screens.apk 3000 2)
add_test(NAME fuzz-hello-exec COMMAND aa_fuzz ${S}/hello-dex.apk 3000 3 Lcom/anyandroid/samples/hello/Hello;)

# ADR-011: an application with android:process runs one Windows process per process (the default),
# each its own runtime: a test of GmsCore keeps up to four processes busy. PROCESSORS tells ctest -j
# what a test takes, so that parallel runs do not starve them (Cronet's 4 s QUIC handshake, the
# probes' waits): the first process plus its children, as their runs show (GmsCore in a single
# process, many threads busy, counts for two).
foreach(spec
    "e2e-process-gmscore-add-account 4" "e2e-process-gmscore-add-account-single-process 4" "e2e-net-gmscore-fcm 4" "e2e-net-fcm-refused 5" "e2e-process-gmscore-settings 3"
    "e2e-process-gmscore-people-schema 3" "e2e-process-playstore-launch 6" "e2e-process-playstore-sign-in 6" "e2e-process-playstore-gmscore 6" "e2e-process-gmscore-signatures 2"
    "e2e-process-gmscore-cronet 2" "e2e-net-gmscore-cronet-quic 2" "e2e-process-microg-switch 2"
    "e2e-process-microg-login 2" "e2e-process-microg-accounts 2" "e2e-process-bind 2" "e2e-process-bind-webview 2"
    "e2e-process-bind-touch 2" "e2e-process-bind-activity 2"
    "e2e-process-bind-activity-back 2" "e2e-process-bind-system-server 3" "e2e-process-bind-self-restart 2"
    "e2e-process-playstore-add-account 6" "e2e-process-bind-other-receiver 3"
    # MediaProvider in its own process (ADR-012 M1 bis) for DeskClock's ringtones and the sound sample.
    "e2e-process-deskclock 3" "e2e-process-deskclock-alarms 3" "e2e-process-deskclock-expand-alarm 3" "e2e-process-deskclock-new-alarm 3" "e2e-process-deskclock-stopwatch 3" "e2e-process-deskclock-timer 3" "e2e-process-deskclock-timer-expired 3" "e2e-process-sound 3"
    "e2e-process-gallery-album 3" "e2e-process-gallery-photo 3")
  string(REPLACE " " ";" spec "${spec}")
  list(GET spec 0 aa_test)
  list(GET spec 1 aa_procs)
  if(TEST ${aa_test})
    set_tests_properties(${aa_test} PROPERTIES PROCESSORS ${aa_procs})
  endif()
endforeach()
# GmsCore and the Play Store: their scripts tap at fixed times after the start (GmsCore ready
# within 70 s on an idle machine); two of them at once, each several processes busy for minutes,
# delayed the screen past the tap under ctest -j6 (add-account tests failing now and then, green
# alone). They never run together.
get_property(aa_all_tests DIRECTORY PROPERTY TESTS)
foreach(aa_test ${aa_all_tests})
  if(aa_test MATCHES "gmscore|playstore|fcm")
    set_tests_properties(${aa_test} PROPERTIES RESOURCE_LOCK gmscore)
  endif()
endforeach()

# Under wine, the first wine program of a session starts wineserver and wine's
# helper processes (services.exe, winedevice.exe, plugplay...), which inherit
# that program's standard output and error and live as long as the server:
# CTest then waits for the first test's pipes until the server ends, or until
# the test's timeout in a full run (the test's own process has ended). The
# fixture starts the server and the helpers first, detached from every test's
# pipes. A server already running is kept if it persists (-p30: an earlier run's
# fixture); another one (the build's apkgen's, say, about to exit) is waited
# for first (bounded: one kept alive by unrelated wine programs is not the
# tests' to wait for).
if(CMAKE_CROSSCOMPILING_EMULATOR)
  list(GET CMAKE_CROSSCOMPILING_EMULATOR 0 aa_wine)
  get_filename_component(aa_emulator ${aa_wine} NAME)
  find_program(AA_WINESERVER wineserver)
  if(aa_emulator MATCHES "^wine" AND AA_WINESERVER)
    add_test(NAME wineserver COMMAND sh -c "exec </dev/null >/dev/null 2>&1; '${AA_WINESERVER}' -p30 || pgrep -a wineserver | grep -q -- ' -p30' || { timeout 30 '${AA_WINESERVER}' -w; '${AA_WINESERVER}' -p30; }; '${aa_wine}' cmd /c exit; exit 0")
    set_tests_properties(wineserver PROPERTIES FIXTURES_SETUP wineserver)
    get_property(aa_tests DIRECTORY PROPERTY TESTS)
    list(REMOVE_ITEM aa_tests wineserver)
    foreach(t ${aa_tests})
      # Added to the fixtures a test already requires (e2e-process-deskclock: gsi-apps).
      set_property(TEST ${t} APPEND PROPERTY FIXTURES_REQUIRED wineserver)
    endforeach()
  endif()
endif()

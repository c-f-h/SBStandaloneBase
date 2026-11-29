add_executable(test_protocol protocol/test_protocol.c ../native/sbbase/src/protocol.c)
target_include_directories(test_protocol PRIVATE ../native/sbbase/include)
add_test(NAME protocol COMMAND test_protocol)
if(TARGET local_playback)
  add_executable(test_local_playback local_playback/test_sessions.c
    ../native/sbwebserver/third_party/mongoose.c)
  target_include_directories(test_local_playback PRIVATE ../native/sbwebserver/third_party)
  target_compile_definitions(test_local_playback PRIVATE _GNU_SOURCE
    MG_ENABLE_EPOLL=0 MG_ENABLE_POLL=1)
  target_compile_options(test_local_playback PRIVATE -UNDEBUG)
  target_link_libraries(test_local_playback PRIVATE local_playback)
  add_test(NAME local_playback_sessions COMMAND test_local_playback)
endif()
add_executable(test_nowplaying nowplaying/test_nowplaying.c ../native/sbbase/src/nowplaying.c)
target_include_directories(test_nowplaying PRIVATE ../native/sbbase/include)
add_test(NAME nowplaying_unit COMMAND test_nowplaying)
add_executable(test_alarms alarms/test_alarms.c
  ../native/sbbase/src/alarms.c ../native/sbbase/src/nowplaying.c)
target_include_directories(test_alarms PRIVATE ../native/sbbase/include)
add_test(NAME alarms_unit COMMAND test_alarms)
add_executable(test_sleep alarms/test_sleep.c ../native/sbbase/src/sleep.c ../native/sbbase/src/nowplaying.c)
target_include_directories(test_sleep PRIVATE ../native/sbbase/include)
add_test(NAME sleep_unit COMMAND test_sleep)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_library(backup_rename_fault SHARED backup/fault_rename.c)
  target_link_libraries(backup_rename_fault PRIVATE dl)
  add_executable(test_artwork_settings images/test_artwork_settings.c
    ../native/sbwebserver/src/settings.c)
  target_include_directories(test_artwork_settings PRIVATE ../native/sbwebserver/src)
  add_test(NAME artwork_settings_defaults COMMAND test_artwork_settings)
  find_package(Threads REQUIRED)
  add_executable(test_local_playback_http_clock local_playback/test_http_clock.c
    ../native/sbwebserver/third_party/mongoose.c)
  target_include_directories(test_local_playback_http_clock PRIVATE
    ../native/sbwebserver/src ../native/sbwebserver/third_party)
  target_compile_definitions(test_local_playback_http_clock PRIVATE _GNU_SOURCE
    MG_ENABLE_EPOLL=0 MG_ENABLE_POLL=1)
  target_compile_options(test_local_playback_http_clock PRIVATE -UNDEBUG)
  target_link_libraries(test_local_playback_http_clock PRIVATE local_playback
    Threads::Threads "-Wl,--wrap=mg_millis")
  add_test(NAME local_playback_http_clock COMMAND test_local_playback_http_clock)
  add_executable(test_http_trace images/test_http_trace.c)
  target_link_libraries(test_http_trace PRIVATE Threads::Threads)
  add_test(NAME http_trace_native COMMAND test_http_trace)
  add_executable(test_trace_budget images/test_trace_budget.c ../native/common/service_log.c)
  target_compile_definitions(test_trace_budget PRIVATE SB_SERVICE_LOG_ENABLED=1)
  target_compile_options(test_trace_budget PRIVATE -UNDEBUG)
  target_link_libraries(test_trace_budget PRIVATE "-Wl,--wrap=clock_gettime")
  add_test(NAME http_trace_budget COMMAND test_trace_budget)
  add_executable(test_mongoose_clock protocol/test_mongoose_clock.c
    ../native/sbwebserver/third_party/mongoose.c)
  target_include_directories(test_mongoose_clock PRIVATE ../native/sbwebserver/third_party)
  target_compile_definitions(test_mongoose_clock PRIVATE _GNU_SOURCE
    MG_ENABLE_EPOLL=0 MG_ENABLE_POLL=1)
  target_link_libraries(test_mongoose_clock PRIVATE Threads::Threads
    "-Wl,--wrap=clock_gettime" "-Wl,--wrap=gettimeofday")
  add_test(NAME mongoose_clock_fallback COMMAND test_mongoose_clock)
endif()
add_test(NAME squeezeplay_artwork_patch COMMAND sh
  ${CMAKE_SOURCE_DIR}/tests/comet/test_artwork_patch.sh
  ${CMAKE_SOURCE_DIR}/scripts/patch-squeezeplay-artwork.sh)
add_test(NAME storage COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/storage/test_storage.sh $<TARGET_FILE:sb-storage-helper>)
add_test(NAME storage_boothelper COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/storage/test_boothelper.sh ${CMAKE_SOURCE_DIR}/scripts/sbdata-boot.sh)
add_test(NAME extended_storage COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/storage/test_extended_storage.sh
  ${CMAKE_SOURCE_DIR}/scripts/storage-setup.sh
  ${CMAKE_SOURCE_DIR}/scripts/storage-boot.sh
  $<TARGET_FILE:sb-storage-helper>
  ${CMAKE_SOURCE_DIR}/artifacts/sbubifs-authorized.ko
  ${CMAKE_SOURCE_DIR}/artifacts/ubi/sbdata-empty.ubifs)
find_program(LUA_EXECUTABLE NAMES lua lua5.1)
if(LUA_EXECUTABLE)
  add_test(NAME local_playback_bridge_lua COMMAND ${LUA_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/local_playback/test_bridge.lua ${CMAKE_SOURCE_DIR})
  if(EXISTS "${CMAKE_SOURCE_DIR}/../SBStandalone/applet/StandaloneRadio/LocalFilePlayback.lua")
    add_test(NAME local_playback_radio_contract COMMAND ${LUA_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/local_playback/test_bridge.lua ${CMAKE_SOURCE_DIR}
      ${CMAKE_SOURCE_DIR}/../SBStandalone/applet/StandaloneRadio/LocalFilePlayback.lua)
  endif()
  add_test(NAME touch_bridge_lua COMMAND ${LUA_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/remote/test_touch_bridge.lua ${CMAKE_SOURCE_DIR})
  add_test(NAME platform_identity COMMAND ${LUA_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_platform.lua ${CMAKE_SOURCE_DIR})
  add_test(NAME alarm_playback_lua COMMAND ${LUA_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/alarms/test_playback.lua ${CMAKE_SOURCE_DIR})
  add_test(NAME firmware_physical_input COMMAND ${LUA_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/firmware/test_physical.lua ${CMAKE_SOURCE_DIR})
  add_test(NAME firmware_bridge_lua COMMAND ${LUA_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/firmware/test_bridge.lua ${CMAKE_SOURCE_DIR})
  add_test(NAME storage_recovery_menu COMMAND ${LUA_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/storage/test_recovery_menu.lua ${CMAKE_SOURCE_DIR})
  add_test(NAME storage_recovery_manager COMMAND ${LUA_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/storage/test_storage_recovery_manager.lua
    ${CMAKE_SOURCE_DIR})
  add_test(NAME artwork_lua COMMAND ${LUA_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/images/test_artwork.lua ${CMAKE_SOURCE_DIR})
  set(SB_RADIO_TRANSPORT_FIXTURE "")
  if(EXISTS "${CMAKE_SOURCE_DIR}/../SBStandalone/applet/StandaloneRadio/UrlTransport.lua")
    set(SB_RADIO_TRANSPORT_FIXTURE "${CMAKE_SOURCE_DIR}/../SBStandalone/applet/StandaloneRadio")
  endif()
  add_test(NAME image_helper_lua COMMAND ${LUA_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/images/test_image_helper.lua ${CMAKE_SOURCE_DIR} ${SB_RADIO_TRANSPORT_FIXTURE})
  add_test(NAME installer_compat_lua COMMAND ${LUA_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/images/test_installer_compat.lua ${CMAKE_SOURCE_DIR})
  add_test(NAME installer_transaction_lua COMMAND ${LUA_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/images/test_installer_transaction.lua ${CMAKE_SOURCE_DIR})
  add_test(NAME http_trace_lua COMMAND ${LUA_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/images/test_http_trace.lua ${CMAKE_SOURCE_DIR})
  add_test(NAME extended_storage_lua_state COMMAND ${LUA_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/storage/test_extended_storage_state.lua
    ${CMAKE_SOURCE_DIR}/applet)
  add_test(NAME server_migration_lua COMMAND ${LUA_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/comet/test_server_migration.lua
    ${CMAKE_SOURCE_DIR})
  add_test(NAME comet_replay_lua COMMAND ${LUA_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/comet/test_replay.lua ${CMAKE_SOURCE_DIR})
  add_test(NAME network_address_lua COMMAND ${LUA_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/comet/test_network_address.lua
    ${CMAKE_SOURCE_DIR})
endif()

find_program(NODE_EXECUTABLE NAMES node nodejs)
if(NODE_EXECUTABLE)
  add_test(NAME remote_pixel_decode COMMAND ${NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/remote/test_pixels.js ${CMAKE_SOURCE_DIR}/native/sbwebserver/web/js/remote.js)
  add_test(NAME process_monitor_frontend COMMAND ${NODE_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/monitor/test_performance_logic.js
    ${CMAKE_SOURCE_DIR}/native/sbwebserver/web/js/performance.js)
endif()
add_test(NAME storage_updater COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/storage/test_updater.sh $<TARGET_FILE:sb-storage-updater>)
add_executable(test_remote_framebuffer remote/test_framebuffer.c ../native/sbwebserver/src/remote_framebuffer.c)
target_include_directories(test_remote_framebuffer PRIVATE ../native/sbwebserver/src)
add_test(NAME remote_framebuffer COMMAND test_remote_framebuffer)
if(NOT WIN32)
  add_test(NAME applet_repository COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/repository/test_repository.sh $<TARGET_FILE:sbwebserver>)
endif()
if(NOT WIN32)
  find_package(Python3 COMPONENTS Interpreter)
  if(Python3_FOUND AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING)
    add_test(NAME nowplaying_metadata COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/nowplaying/test_metadata.py)
  endif()
  if(Python3_Interpreter_FOUND)
    add_test(NAME local_playback_http COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/local_playback/test_http.py $<TARGET_FILE:sbwebserver>
      ${CMAKE_SOURCE_DIR}/native/sbwebserver/web)
    set_tests_properties(local_playback_http PROPERTIES RUN_SERIAL TRUE TIMEOUT 100
      ENVIRONMENT "SB_CATALOG_SYNC_DISABLED=1")
    add_test(NAME local_playback_package COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/local_playback/test_package.py)
    add_test(NAME storage_firmware_recovery COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/storage/test_firmware_recovery.py
      ${CMAKE_SOURCE_DIR}/scripts/storage-setup.sh
      ${CMAKE_SOURCE_DIR}/scripts/storage-boot.sh $<TARGET_FILE:sb-storage-helper>
      ${CMAKE_SOURCE_DIR}/artifacts/sbubifs-authorized.ko)
    find_package(Threads REQUIRED)
    add_executable(test_catalog_merge repository/test_catalog_merge.c
      ../native/sbwebserver/src/repository.c ../native/sbwebserver/third_party/mongoose.c)
    target_include_directories(test_catalog_merge PRIVATE
      ../native/sbwebserver/src ../native/sbwebserver/third_party)
    target_compile_definitions(test_catalog_merge PRIVATE _GNU_SOURCE MG_ENABLE_EPOLL=0 MG_ENABLE_POLL=1)
    target_link_libraries(test_catalog_merge PRIVATE Threads::Threads)
    add_test(NAME catalog_merge COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/repository/test_catalog_merge.py $<TARGET_FILE:test_catalog_merge>)
    get_target_property(CATALOG_WEB_SOURCES sbwebserver SOURCES)
    set(CATALOG_TEST_SOURCES)
    foreach(source IN LISTS CATALOG_WEB_SOURCES)
      list(APPEND CATALOG_TEST_SOURCES "${CMAKE_SOURCE_DIR}/native/sbwebserver/${source}")
    endforeach()
    add_executable(sbwebserver_catalog_test ${CATALOG_TEST_SOURCES})
    target_include_directories(sbwebserver_catalog_test PRIVATE
      ../native/sbwebserver/src ../native/sbwebserver/third_party ../native/sbbase/include)
    target_compile_definitions(sbwebserver_catalog_test PRIVATE _GNU_SOURCE SB_CATALOG_TESTING SB_FIRMWARE_TESTING SB_IMAGE_TESTING
      MG_ENABLE_EPOLL=0 MG_ENABLE_POLL=1 MG_ENABLE_DIRLIST=0 MG_ENABLE_SSI=0)
    find_package(ZLIB REQUIRED)
    target_link_libraries(sbwebserver_catalog_test PRIVATE local_playback Threads::Threads ZLIB::ZLIB)
    add_test(NAME local_playback_maintenance COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/local_playback/test_maintenance.py $<TARGET_FILE:sbwebserver_catalog_test>
      ${CMAKE_SOURCE_DIR}/native/sbwebserver/web)
    set_tests_properties(local_playback_maintenance PROPERTIES RUN_SERIAL TRUE TIMEOUT 20)
    add_executable(test_firmware_image firmware/image_check.c
      ../native/sbwebserver/src/firmware_image.c ../native/sbwebserver/third_party/mongoose.c)
    target_include_directories(test_firmware_image PRIVATE
      ../native/sbwebserver/src ../native/sbwebserver/third_party)
    target_compile_definitions(test_firmware_image PRIVATE _GNU_SOURCE MG_ENABLE_EPOLL=0 MG_ENABLE_POLL=1)
    target_link_libraries(test_firmware_image PRIVATE Threads::Threads ZLIB::ZLIB)
    add_test(NAME firmware_image COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/firmware/test_image.py $<TARGET_FILE:test_firmware_image>)
    add_test(NAME firmware_http COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/firmware/test_http.py $<TARGET_FILE:sbwebserver_catalog_test>
      ${CMAKE_SOURCE_DIR}/native/sbwebserver/web)
    add_test(NAME firmware_upload COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/firmware/test_upload.py $<TARGET_FILE:sbwebserver_catalog_test>
      ${CMAKE_SOURCE_DIR}/native/sbwebserver/web)
    add_test(NAME firmware_checksum_download COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/firmware/test_download.py $<TARGET_FILE:sbwebserver_catalog_test>
      ${CMAKE_SOURCE_DIR}/native/sbwebserver/web)
    add_test(NAME storage_native_boot COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/storage/test_native_boot.py
      ${CMAKE_SOURCE_DIR}/scripts/storage-boot.sh)
    add_test(NAME catalog_sync COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/repository/test_catalog_sync.py $<TARGET_FILE:sbwebserver_catalog_test>
      ${CMAKE_SOURCE_DIR}/native/sbwebserver/web)
    add_executable(test_public_address images/test_public_address.c)
    add_test(NAME image_public_address COMMAND test_public_address)
    add_test(NAME svg_renderer COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/images/test_renderer.py $<TARGET_FILE:svgpngrenderer>)
    add_test(NAME raster_renderer COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/images/test_raster.py $<TARGET_FILE:svgpngrenderer>)
    add_test(NAME svg_image_http COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/images/test_image_http.py $<TARGET_FILE:sbwebserver>
      $<TARGET_FILE:svgpngrenderer> ${CMAKE_SOURCE_DIR}/native/sbwebserver/web)
    if(TARGET sbproxy)
      find_package(CURL REQUIRED)
      find_package(Threads REQUIRED)
      add_executable(test_tls_diagnostics tls/test_tls_diagnostics.c)
      target_link_libraries(test_tls_diagnostics PRIVATE CURL::libcurl Threads::Threads)
      add_test(NAME proxy_tls_diagnostics COMMAND test_tls_diagnostics)
      add_executable(sbproxy_test ../native/sbproxy/sbproxy.c
        ../native/sbproxy/hls_playlist.c ../native/sbproxy/hls_audio.c ../native/sbproxy/hls_relay.c
        ../native/sbproxy/hls_id3.c ../native/sbproxy/hls_metadata.c ../native/common/service_log.c)
      target_compile_definitions(sbproxy_test PRIVATE _GNU_SOURCE SB_PROXY_TESTING SB_SERVICE_LOG_ENABLED=1)
      target_link_libraries(sbproxy_test PRIVATE CURL::libcurl Threads::Threads)
      add_test(NAME proxy_trace_logging COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/test_proxy_trace_log.py $<TARGET_FILE:sbproxy_test>)
      add_test(NAME proxy_tls_integration COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tls/test_proxy_tls.py $<TARGET_FILE:sbproxy_test>)
      add_test(NAME proxy_worker_recovery COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tls/test_proxy_workers.py $<TARGET_FILE:sbproxy_test>)
      add_executable(test_hls images/test_hls.c ../native/sbproxy/hls_playlist.c ../native/sbproxy/hls_audio.c ../native/sbproxy/hls_id3.c)
      add_executable(test_hls_id3 images/test_hls_id3.c ../native/sbproxy/hls_id3.c)
      add_test(NAME hls_id3 COMMAND test_hls_id3)
      add_executable(test_hls_wait images/test_hls_wait.c)
      target_link_libraries(test_hls_wait PRIVATE Threads::Threads)
      add_test(NAME hls_metadata_wait COMMAND test_hls_wait)
      target_link_libraries(test_hls PRIVATE CURL::libcurl)
      add_test(NAME hls_native COMMAND test_hls)
      add_test(NAME hls_streaming COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/images/test_hls_http.py $<TARGET_FILE:sbproxy_test>)
      set_tests_properties(hls_streaming PROPERTIES ENVIRONMENT "SB_HLS_TEST_TIMEOUT=1")
      add_test(NAME artwork_proxy_streaming COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/images/test_artwork_proxy.py $<TARGET_FILE:sbproxy_test>)
      add_test(NAME image_proxy_guard COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/images/test_proxy_guard.py $<TARGET_FILE:sbproxy>)
    endif()
    add_test(NAME comet_connections COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/comet/test_connections.py $<TARGET_FILE:sbbase>)
    add_test(NAME alarms_comet COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/alarms/test_comet.py $<TARGET_FILE:sbbase>)
    add_test(NAME firmware_comet COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/firmware/test_comet.py $<TARGET_FILE:sbbase>)
    add_test(NAME comet_menustatus COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/comet/test_menustatus.py $<TARGET_FILE:sbbase>)
    add_test(NAME comet_server_switch COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/comet/test_server_switch.py $<TARGET_FILE:sbbase>)
    add_test(NAME comet_catalog_targets COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/comet/test_catalog_targets.py $<TARGET_FILE:sbbase>)
    add_test(NAME nowplaying_poc COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/comet/test_nowplaying.py $<TARGET_FILE:sbbase>)
    add_test(NAME nowplaying_api COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/comet/test_nowplaying_api.py $<TARGET_FILE:sbbase>)
    add_test(NAME lpt_geometry COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/storage/test_lpt_geometry.py)
    add_test(NAME superblock_patch COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/storage/test_superblock_patch.py)
    add_test(NAME remote_http COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/remote/test_remote_http.py $<TARGET_FILE:sbwebserver> ${CMAKE_SOURCE_DIR}/native/sbwebserver/web)
    add_test(NAME radio_management_http COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/radio/test_radio_http.py $<TARGET_FILE:sbwebserver> ${CMAKE_SOURCE_DIR}/native/sbwebserver/web)
    add_test(NAME web_access_pairing COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/auth/test_web_pairing.py $<TARGET_FILE:sbwebserver> ${CMAKE_SOURCE_DIR}/native/sbwebserver/web)
    add_test(NAME configuration_backup COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/backup/test_backup.py $<TARGET_FILE:sbwebserver> ${CMAKE_SOURCE_DIR}/native/sbwebserver/web $<TARGET_FILE:backup_rename_fault>)
    add_test(NAME system_log_viewer COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/logs/test_logs_http.py $<TARGET_FILE:sbwebserver> ${CMAKE_SOURCE_DIR}/native/sbwebserver/web)
    add_test(NAME process_monitor COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/monitor/test_monitor_http.py $<TARGET_FILE:sbwebserver> ${CMAKE_SOURCE_DIR}/native/sbwebserver/web)
    add_test(NAME cpu_accounting_diagnostic COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/monitor/test_cpu_diagnostic.py)
    set_tests_properties(applet_repository svg_image_http remote_http
      radio_management_http web_access_pairing system_log_viewer process_monitor
      PROPERTIES ENVIRONMENT "SB_CATALOG_SYNC_DISABLED=1")
  endif()
endif()

if(Python3_Interpreter_FOUND AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING)
  add_test(NAME applet_only_deployment COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/deployment/test_applet_only_deployment.py -v)
  add_test(NAME full_package_deployment COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/test_deploy_full.py -v)
  set_tests_properties(applet_only_deployment PROPERTIES TIMEOUT 90)
  set_tests_properties(full_package_deployment PROPERTIES TIMEOUT 120)
  add_library(service_log_test_sender SHARED ../native/common/service_log.c)
  target_compile_definitions(service_log_test_sender PRIVATE SB_LOG_RATE_PER_MINUTE=10000)
  add_test(NAME service_log_sender COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/test_service_log.py $<TARGET_FILE:service_log_test_sender>)
  add_test(NAME sbbase_service_log COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/test_sbbase_service_log.py $<TARGET_FILE:sbbase>)
  add_test(NAME sbwebserver_service_log COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/test_sbwebserver_service_log.py $<TARGET_FILE:sbwebserver>)
  if(TARGET sbproxy)
    add_test(NAME sbproxy_service_log COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/test_sbbase_service_log.py $<TARGET_FILE:sbproxy> proxy)
  endif()
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING)
  add_executable(test_trusted_lan auth/test_trusted_lan.c
    ../native/sbwebserver/src/auth.c ../native/sbwebserver/third_party/mongoose.c)
  target_include_directories(test_trusted_lan PRIVATE ../native/sbwebserver/src ../native/sbwebserver/third_party)
  target_compile_definitions(test_trusted_lan PRIVATE _GNU_SOURCE MG_ENABLE_EPOLL=0 MG_ENABLE_POLL=1)
  target_compile_options(test_trusted_lan PRIVATE -UNDEBUG)
  target_link_libraries(test_trusted_lan PRIVATE Threads::Threads)
  add_test(NAME trusted_lan_peers COMMAND test_trusted_lan)
  if(Python3_Interpreter_FOUND)
    add_test(NAME trusted_lan_http COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/auth/test_trusted_lan.py $<TARGET_FILE:sbwebserver> ${CMAKE_SOURCE_DIR}/native/sbwebserver/web)
  endif()
endif()

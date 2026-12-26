cmake_minimum_required(VERSION 3.24)
project(k2_unlocked_camera VERSION 0.1.0 LANGUAGES C)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
  message(FATAL_ERROR "Use a separate build directory")
endif()
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
  message(FATAL_ERROR "The camera prototype requires Linux V4L2")
endif()
set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type")
set(K2_CAMERA_INTERFACE "" CACHE STRING "ICE interface prefix; empty selects the first active interface")
if(NOT K2_CAMERA_INTERFACE MATCHES "^[A-Za-z0-9_.:-]*$")
  message(FATAL_ERROR "Invalid camera interface prefix")
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
execute_process(COMMAND "${Python3_EXECUTABLE}" -c "import jinja2, jsonschema"
  RESULT_VARIABLE PYTHON_MODULE_STATUS)
if(NOT PYTHON_MODULE_STATUS EQUAL 0)
  message(FATAL_ERROR "Build Python requires jinja2 and jsonschema; set Python3_EXECUTABLE if needed")
endif()
find_program(PATCH_EXECUTABLE patch REQUIRED)
include(ExternalProject)
include(CTest)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/libjuice-relay.patch"
  "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/libpeer-ice.patch"
  "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/libpeer-camera.patch"
  "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/libpeer-service.patch"
  "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/civetweb-http.patch")

set(UPSTREAM "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libpeer")
if(NOT EXISTS "${UPSTREAM}/third_party/mbedtls/tf-psa-crypto/CMakeLists.txt")
  message(FATAL_ERROR "Initialize dependencies with tools/bootstrap.sh")
endif()
# Keep patches and generated configuration out of the dependency checkout.
set(PEER_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/libpeer")
file(REMOVE_RECURSE "${PEER_SOURCE}")
file(MAKE_DIRECTORY "${PEER_SOURCE}")
file(COPY "${UPSTREAM}/src" "${UPSTREAM}/include" DESTINATION "${PEER_SOURCE}")
execute_process(COMMAND "${PATCH_EXECUTABLE}" --batch -p1 -i
  "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/libpeer-camera.patch"
  WORKING_DIRECTORY "${PEER_SOURCE}" COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${PATCH_EXECUTABLE}" --batch -p1 -i
  "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/libpeer-service.patch"
  WORKING_DIRECTORY "${PEER_SOURCE}" COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${PATCH_EXECUTABLE}" --batch -p1 -i
  "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/libpeer-ice.patch"
  WORKING_DIRECTORY "${PEER_SOURCE}" COMMAND_ERROR_IS_FATAL ANY)
file(READ "${PEER_SOURCE}/src/config.h" PEER_CONFIG)
string(REPLACE "#define CONFIG_MTU (1300)" "#define CONFIG_MTU (1400)" PEER_CONFIG "${PEER_CONFIG}")
file(WRITE "${PEER_SOURCE}/src/config.h" "${PEER_CONFIG}")

set(DEPS_PREFIX "${CMAKE_CURRENT_BINARY_DIR}/deps")
set(DEPENDENCY_ARGS
  "-DCMAKE_BUILD_TYPE=Release" "-DBUILD_SHARED_LIBS=OFF"
  "-DCMAKE_INSTALL_PREFIX=${DEPS_PREFIX}" "-DCMAKE_INSTALL_LIBDIR=lib"
  "-DCMAKE_POLICY_VERSION_MINIMUM=3.5"
  "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}"
  "-DPython3_EXECUTABLE=${Python3_EXECUTABLE}")
if(CMAKE_TOOLCHAIN_FILE)
  # Nested projects configure in another directory, including on reconfigure.
  get_filename_component(K2_TOOLCHAIN_FILE "${CMAKE_TOOLCHAIN_FILE}" REALPATH
    BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
  list(APPEND DEPENDENCY_ARGS "-DCMAKE_TOOLCHAIN_FILE=${K2_TOOLCHAIN_FILE}")
endif()
ExternalProject_Add(camera_tls
  SOURCE_DIR "${UPSTREAM}/third_party/mbedtls"
  CMAKE_ARGS ${DEPENDENCY_ARGS} -DENABLE_TESTING=OFF -DENABLE_PROGRAMS=OFF
    "-DMBEDTLS_USER_CONFIG_FILE=${CMAKE_CURRENT_SOURCE_DIR}/cmake/mbedtls-user-config.h"
  BUILD_BYPRODUCTS "${DEPS_PREFIX}/lib/libmbedtls.a"
    "${DEPS_PREFIX}/lib/libmbedx509.a" "${DEPS_PREFIX}/lib/libtfpsacrypto.a")
if(CMAKE_CROSSCOMPILING)
  set(K2_SRTP_OPENSSL_DEFAULT OFF)
else()
  set(K2_SRTP_OPENSSL_DEFAULT ON)
endif()
option(K2_SRTP_OPENSSL "Use OpenSSL's optimized SRTP crypto backend" ${K2_SRTP_OPENSSL_DEFAULT})
set(SRTP_CRYPTO_ARGS "-DENABLE_OPENSSL=${K2_SRTP_OPENSSL}")
if(K2_SRTP_OPENSSL)
  if(CMAKE_CROSSCOMPILING AND (NOT OPENSSL_CRYPTO_LIBRARY OR NOT OPENSSL_INCLUDE_DIR))
    message(FATAL_ERROR "Cross OpenSSL requires explicit target OPENSSL_CRYPTO_LIBRARY and OPENSSL_INCLUDE_DIR")
  endif()
  find_package(OpenSSL 3 REQUIRED COMPONENTS Crypto)
  list(APPEND SRTP_CRYPTO_ARGS "-DOPENSSL_CRYPTO_LIBRARY=${OPENSSL_CRYPTO_LIBRARY}"
    "-DOPENSSL_INCLUDE_DIR=${OPENSSL_INCLUDE_DIR}")
endif()
ExternalProject_Add(camera_srtp
  SOURCE_DIR "${UPSTREAM}/third_party/libsrtp"
  BINARY_DIR "${CMAKE_CURRENT_BINARY_DIR}/srtp-${K2_SRTP_OPENSSL}"
  CMAKE_ARGS ${DEPENDENCY_ARGS} -DTEST_APPS=OFF ${SRTP_CRYPTO_ARGS}
  BUILD_BYPRODUCTS "${DEPS_PREFIX}/lib/libsrtp2.a")

set(PEER_FILES address agent base64 dtls_srtp ice mdns peer peer_connection
  ports rtcp rtp sctp sdp socket stun utils)
set(PEER_SOURCES)
foreach(name IN LISTS PEER_FILES)
  list(APPEND PEER_SOURCES "${PEER_SOURCE}/src/${name}.c")
endforeach()
add_library(camera_peer STATIC ${PEER_SOURCES})
add_dependencies(camera_peer camera_tls camera_srtp)
target_include_directories(camera_peer PUBLIC "${PEER_SOURCE}/src"
  "${PEER_SOURCE}/include" "${DEPS_PREFIX}/include")
target_compile_definitions(camera_peer PUBLIC
  MBEDTLS_USER_CONFIG_FILE="${CMAKE_CURRENT_SOURCE_DIR}/cmake/mbedtls-user-config.h")
target_compile_definitions(camera_peer PRIVATE CONFIG_DTLS_USE_ECDSA=1
  CONFIG_USE_USRSCTP=0 LOG_LEVEL=0 CONFIG_STUN_KEEPALIVE_INTERVAL=5000)
# Upstream defines this unconditionally; replace only in the build copy.
file(READ "${PEER_SOURCE}/src/config.h" PEER_CONFIG)
string(REPLACE "#define CONFIG_IFACE_PREFIX \"\""
  "#define CONFIG_IFACE_PREFIX \"${K2_CAMERA_INTERFACE}\"" PEER_CONFIG "${PEER_CONFIG}")
file(WRITE "${PEER_SOURCE}/src/config.h" "${PEER_CONFIG}")
target_link_libraries(camera_peer PUBLIC
  "${DEPS_PREFIX}/lib/libsrtp2.a" "${DEPS_PREFIX}/lib/libmbedtls.a"
  "${DEPS_PREFIX}/lib/libmbedx509.a" "${DEPS_PREFIX}/lib/libtfpsacrypto.a" m pthread)
if(K2_SRTP_OPENSSL)
  target_link_libraries(camera_peer PUBLIC OpenSSL::Crypto)
endif()
option(K2_BUILD_PROTOTYPE "Build the legacy single-viewer benchmark" OFF)
if(K2_BUILD_PROTOTYPE)
  add_executable(k2-camera-prototype src/prototype/camera.c src/prototype/camera_wait.c)
  target_compile_options(k2-camera-prototype PRIVATE -Wall -Wextra -Werror)
  target_link_libraries(k2-camera-prototype PRIVATE camera_peer)
  if(CMAKE_CROSSCOMPILING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
    target_link_options(k2-camera-prototype PRIVATE -static)
  endif()
  if(BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
    add_executable(camera-wait-test tests/camera_wait_test.c src/prototype/camera_wait.c)
    target_include_directories(camera-wait-test PRIVATE src/prototype)
    target_compile_options(camera-wait-test PRIVATE -Wall -Wextra -Werror)
    add_test(NAME camera-wait COMMAND camera-wait-test)
    add_test(NAME prototype-help COMMAND k2-camera-prototype --help)
    add_test(NAME prototype-invalid-option COMMAND k2-camera-prototype --invalid)
    set_tests_properties(prototype-invalid-option PROPERTIES WILL_FAIL TRUE)
  endif()
endif()

add_library(camera_json STATIC "${UPSTREAM}/third_party/cJSON/cJSON.c")
target_include_directories(camera_json PUBLIC "${UPSTREAM}/third_party/cJSON")
set(HTTP_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/civetweb")
file(COPY third_party/civetweb/src third_party/civetweb/include DESTINATION "${HTTP_SOURCE}")
execute_process(COMMAND "${PATCH_EXECUTABLE}" --batch -p1 -i
  "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/civetweb-http.patch"
  WORKING_DIRECTORY "${HTTP_SOURCE}" COMMAND_ERROR_IS_FATAL ANY)
add_library(camera_http STATIC "${HTTP_SOURCE}/src/civetweb.c")
target_include_directories(camera_http PUBLIC third_party/civetweb/include)
target_compile_definitions(camera_http PRIVATE NO_SSL NO_CGI NO_CACHING USE_WEBSOCKET NO_FILES NO_SSI)
target_link_libraries(camera_http PUBLIC pthread ${CMAKE_DL_LIBS})
set(NO_TESTS ON CACHE BOOL "Disable libjuice examples/tests" FORCE)
if(BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
  set(NO_SERVER OFF CACHE BOOL "Allow private relay fixtures" FORCE)
else()
  set(NO_SERVER ON CACHE BOOL "Exclude relay server from production builds" FORCE)
endif()
set(JUICE_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/libjuice-source")
file(REMOVE_RECURSE "${JUICE_SOURCE}")
file(MAKE_DIRECTORY "${JUICE_SOURCE}")
file(COPY third_party/libjuice/src third_party/libjuice/include third_party/libjuice/cmake
  third_party/libjuice/CMakeLists.txt third_party/libjuice/LICENSE DESTINATION "${JUICE_SOURCE}")
execute_process(COMMAND "${PATCH_EXECUTABLE}" --batch -p1 -i
  "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/libjuice-relay.patch"
  WORKING_DIRECTORY "${JUICE_SOURCE}" COMMAND_ERROR_IS_FATAL ANY)
add_subdirectory("${JUICE_SOURCE}" "${CMAKE_CURRENT_BINARY_DIR}/libjuice-build" EXCLUDE_FROM_ALL)
target_compile_options(juice-static PRIVATE -ffunction-sections -fdata-sections)
# Both pinned C dependencies expose generic internal symbols; namespace collisions
# at compilation without modifying either upstream source checkout.
target_compile_definitions(juice-static PRIVATE
  addr_set_port=k2juice_addr_set_port addr_to_string=k2juice_addr_to_string agent_create=k2juice_agent_create
  agent_destroy=k2juice_agent_destroy agent_get_local_description=k2juice_agent_get_local_description
  agent_send=k2juice_agent_send agent_update_candidate_pairs=k2juice_agent_update_candidate_pairs
  agent_set_remote_description=k2juice_agent_set_remote_description)
add_library(camera_service_core STATIC src/network.c src/ice_transport.c src/source.c src/service_config.c src/signaling.c src/h264_cache.c src/snapshot.c src/rtsp_server.c)
target_compile_options(camera_service_core PRIVATE -Wall -Wextra -Werror)
target_link_libraries(camera_service_core PUBLIC camera_json camera_peer juice-static m)

execute_process(COMMAND git describe --always --dirty
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
  OUTPUT_VARIABLE K2_REVISION OUTPUT_STRIP_TRAILING_WHITESPACE)
add_executable(k2-camera src/service.c)
target_link_options(k2-camera PRIVATE -Wl,--gc-sections)
target_compile_options(k2-camera PRIVATE -Wall -Wextra -Werror)
target_compile_definitions(k2-camera PRIVATE K2_REVISION="${K2_REVISION}")
if(K2_SRTP_OPENSSL)
  target_compile_definitions(k2-camera PRIVATE K2_SRTP_BACKEND="openssl")
else()
  target_compile_definitions(k2-camera PRIVATE K2_SRTP_BACKEND="portable")
endif()
target_link_libraries(k2-camera PRIVATE camera_service_core camera_http)
if(CMAKE_CROSSCOMPILING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
  target_link_options(k2-camera PRIVATE -static)
endif()

if(BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(SNAPSHOT_AV REQUIRED IMPORTED_TARGET libavcodec libavutil)
  find_package(JPEG REQUIRED)
  add_executable(k2-camera-snapshot src/snapshot_helper.c)
  target_compile_options(k2-camera-snapshot PRIVATE -Wall -Wextra -Werror)
  target_link_libraries(k2-camera-snapshot PRIVATE PkgConfig::SNAPSHOT_AV JPEG::JPEG)
  add_test(NAME snapshot-helper COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/snapshot_helper_test.py" $<TARGET_FILE:k2-camera-snapshot>)
  pkg_check_modules(SNAPSHOT_GST REQUIRED IMPORTED_TARGET gstreamer-1.0)
  add_executable(k2-camera-snapshot-hw src/snapshot_hw.c)
  target_compile_options(k2-camera-snapshot-hw PRIVATE -Wall -Wextra -Werror)
  target_link_libraries(k2-camera-snapshot-hw PRIVATE PkgConfig::SNAPSHOT_GST)
  add_test(NAME snapshot-hardware-pipeline COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/snapshot_helper_test.py" $<TARGET_FILE:k2-camera-snapshot-hw>)
  set_tests_properties(snapshot-hardware-pipeline PROPERTIES ENVIRONMENT "K2_CAMERA_GST_DECODER=avdec_h264")
  add_library(address-fixture MODULE tests/address_fixture.c)
  target_compile_options(address-fixture PRIVATE -Wall -Wextra -Werror)
  add_test(NAME network-refresh COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/network_refresh.py" $<TARGET_FILE:k2-camera> $<TARGET_FILE:address-fixture>)
  set_tests_properties(network-refresh PROPERTIES TIMEOUT 20)
  add_executable(network-test tests/network_test.c src/network.c)
  target_include_directories(network-test PRIVATE src)
  target_compile_options(network-test PRIVATE -Wall -Wextra -Werror)
  target_link_options(network-test PRIVATE -Wl,--wrap=getifaddrs -Wl,--wrap=freeifaddrs
    -Wl,--wrap=socket -Wl,--wrap=connect -Wl,--wrap=getsockname -Wl,--wrap=close)
  add_test(NAME network-addresses COMMAND network-test)
  add_executable(ice-transport-test tests/ice_transport_test.c)
  target_include_directories(ice-transport-test PRIVATE src)
  target_link_libraries(ice-transport-test PRIVATE camera_service_core)
  add_test(NAME ice-transport COMMAND ice-transport-test)
  set_tests_properties(ice-transport PROPERTIES TIMEOUT 25)
  add_executable(turn-fixture tests/turn_fixture.c)
  target_link_libraries(turn-fixture PRIVATE juice-static)
  add_executable(service-core-test tests/service_core_test.c)
  target_include_directories(service-core-test PRIVATE src)
  target_compile_options(service-core-test PRIVATE -Wall -Wextra -Werror)
  target_link_libraries(service-core-test PRIVATE camera_service_core)
  add_test(NAME service-core COMMAND service-core-test)
  add_test(NAME service-help COMMAND k2-camera --help)
  add_test(NAME service-invalid-option COMMAND k2-camera --invalid)
  set_tests_properties(service-invalid-option PROPERTIES WILL_FAIL TRUE)
endif()

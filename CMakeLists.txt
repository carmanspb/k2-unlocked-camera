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

set(UPSTREAM "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libpeer")
if(NOT EXISTS "${UPSTREAM}/third_party/mbedtls/tf-psa-crypto/CMakeLists.txt")
  message(FATAL_ERROR "Initialize dependencies with build-support/bootstrap.sh")
endif()
# Keep patches and generated configuration out of the dependency checkout.
set(PEER_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/libpeer")
file(REMOVE_RECURSE "${PEER_SOURCE}")
file(MAKE_DIRECTORY "${PEER_SOURCE}")
file(COPY "${UPSTREAM}/src" "${UPSTREAM}/include" DESTINATION "${PEER_SOURCE}")
execute_process(COMMAND "${PATCH_EXECUTABLE}" --batch -p1 -i
  "${CMAKE_CURRENT_SOURCE_DIR}/build-support/libpeer-camera.patch"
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
  list(APPEND DEPENDENCY_ARGS "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}")
endif()
ExternalProject_Add(camera_tls
  SOURCE_DIR "${UPSTREAM}/third_party/mbedtls"
  CMAKE_ARGS ${DEPENDENCY_ARGS} -DENABLE_TESTING=OFF -DENABLE_PROGRAMS=OFF
    "-DMBEDTLS_USER_CONFIG_FILE=${CMAKE_CURRENT_SOURCE_DIR}/build-support/mbedtls-user-config.h"
  BUILD_BYPRODUCTS "${DEPS_PREFIX}/lib/libmbedtls.a"
    "${DEPS_PREFIX}/lib/libmbedx509.a" "${DEPS_PREFIX}/lib/libtfpsacrypto.a")
ExternalProject_Add(camera_srtp
  SOURCE_DIR "${UPSTREAM}/third_party/libsrtp"
  CMAKE_ARGS ${DEPENDENCY_ARGS} -DTEST_APPS=OFF -DENABLE_OPENSSL=OFF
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
  MBEDTLS_USER_CONFIG_FILE="${CMAKE_CURRENT_SOURCE_DIR}/build-support/mbedtls-user-config.h")
target_compile_definitions(camera_peer PRIVATE CONFIG_DTLS_USE_ECDSA=1
  CONFIG_USE_USRSCTP=0 LOG_LEVEL=0)
# Upstream defines this unconditionally; replace only in the build copy.
file(READ "${PEER_SOURCE}/src/config.h" PEER_CONFIG)
string(REPLACE "#define CONFIG_IFACE_PREFIX \"\""
  "#define CONFIG_IFACE_PREFIX \"${K2_CAMERA_INTERFACE}\"" PEER_CONFIG "${PEER_CONFIG}")
file(WRITE "${PEER_SOURCE}/src/config.h" "${PEER_CONFIG}")
target_link_libraries(camera_peer PUBLIC
  "${DEPS_PREFIX}/lib/libsrtp2.a" "${DEPS_PREFIX}/lib/libmbedtls.a"
  "${DEPS_PREFIX}/lib/libmbedx509.a" "${DEPS_PREFIX}/lib/libtfpsacrypto.a" m pthread)
add_executable(k2-camera-prototype src/camera.c src/camera_wait.c)
target_compile_options(k2-camera-prototype PRIVATE -Wall -Wextra -Werror)
target_link_libraries(k2-camera-prototype PRIVATE camera_peer)
if(CMAKE_CROSSCOMPILING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
  target_link_options(k2-camera-prototype PRIVATE -static)
endif()
if(BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
  add_executable(camera-wait-test tests/camera_wait_test.c src/camera_wait.c)
  target_include_directories(camera-wait-test PRIVATE src)
  target_compile_options(camera-wait-test PRIVATE -Wall -Wextra -Werror)
  add_test(NAME camera-wait COMMAND camera-wait-test)
  add_test(NAME prototype-help COMMAND k2-camera-prototype --help)
  add_test(NAME prototype-invalid-option COMMAND k2-camera-prototype --invalid)
  set_tests_properties(prototype-invalid-option PROPERTIES WILL_FAIL TRUE)
endif()

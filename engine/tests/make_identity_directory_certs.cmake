if(NOT DEFINED OPENSSL_EXECUTABLE OR OPENSSL_EXECUTABLE STREQUAL "")
  message(FATAL_ERROR "OPENSSL_EXECUTABLE is required")
endif()
if(NOT DEFINED OUTPUT_DIR OR OUTPUT_DIR STREQUAL "")
  message(FATAL_ERROR "OUTPUT_DIR is required")
endif()
file(MAKE_DIRECTORY "${OUTPUT_DIR}")

execute_process(COMMAND "${OPENSSL_EXECUTABLE}" req -x509 -newkey ec
  -pkeyopt ec_paramgen_curve:P-256 -nodes -days 1
  -subj "/CN=Break Directory Test CA" -keyout "${OUTPUT_DIR}/ca.key"
  -out "${OUTPUT_DIR}/ca.pem" RESULT_VARIABLE rc
  OUTPUT_QUIET ERROR_QUIET)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "test CA generation failed")
endif()
file(WRITE "${OUTPUT_DIR}/server.ext"
  "subjectAltName=IP:127.0.0.1,DNS:localhost\nextendedKeyUsage=serverAuth\n")
file(WRITE "${OUTPUT_DIR}/no-ip-server.ext"
  "subjectAltName=DNS:localhost\nextendedKeyUsage=serverAuth\n")
file(WRITE "${OUTPUT_DIR}/client.ext" "extendedKeyUsage=clientAuth\n")

function(sign_directory_leaf name serial extension_file)
  execute_process(COMMAND "${OPENSSL_EXECUTABLE}" req -newkey ec
    -pkeyopt ec_paramgen_curve:P-256 -nodes
    -subj "/CN=Break Directory ${name}" -keyout "${OUTPUT_DIR}/${name}.key"
    -out "${OUTPUT_DIR}/${name}.csr" RESULT_VARIABLE rc
    OUTPUT_QUIET ERROR_QUIET)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "leaf key generation failed: ${name}")
  endif()
  execute_process(COMMAND "${OPENSSL_EXECUTABLE}" x509 -req
    -in "${OUTPUT_DIR}/${name}.csr" -CA "${OUTPUT_DIR}/ca.pem"
    -CAkey "${OUTPUT_DIR}/ca.key" -set_serial "${serial}" -days 1
    -extfile "${OUTPUT_DIR}/${extension_file}" -out "${OUTPUT_DIR}/${name}.pem"
    RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "leaf signing failed: ${name}")
  endif()
endfunction()
sign_directory_leaf(server 2 server.ext)
sign_directory_leaf(no-ip-server 5 no-ip-server.ext)
sign_directory_leaf(client 3 client.ext)

execute_process(COMMAND "${OPENSSL_EXECUTABLE}" req -x509 -newkey ec
  -pkeyopt ec_paramgen_curve:P-256 -nodes -days 1
  -subj "/CN=Break Directory Wrong Test CA"
  -keyout "${OUTPUT_DIR}/wrong-ca.key" -out "${OUTPUT_DIR}/wrong-ca.pem"
  RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "wrong test CA generation failed")
endif()
execute_process(COMMAND "${OPENSSL_EXECUTABLE}" req -newkey ec
  -pkeyopt ec_paramgen_curve:P-256 -nodes
  -subj "/CN=Break Directory wrong-client"
  -keyout "${OUTPUT_DIR}/wrong-client.key"
  -out "${OUTPUT_DIR}/wrong-client.csr" RESULT_VARIABLE rc
  OUTPUT_QUIET ERROR_QUIET)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "wrong client key generation failed")
endif()
execute_process(COMMAND "${OPENSSL_EXECUTABLE}" x509 -req
  -in "${OUTPUT_DIR}/wrong-client.csr" -CA "${OUTPUT_DIR}/wrong-ca.pem"
  -CAkey "${OUTPUT_DIR}/wrong-ca.key" -set_serial 4 -days 1
  -extfile "${OUTPUT_DIR}/client.ext" -out "${OUTPUT_DIR}/wrong-client.pem"
  RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "wrong client signing failed")
endif()

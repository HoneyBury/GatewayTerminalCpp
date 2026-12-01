# Generate local gRPC fixtures with a private, build-specific CA.
file(MAKE_DIRECTORY "${CERT_DIR}")
file(WRITE "${CERT_DIR}/server.ext"
    "basicConstraints=CA:FALSE\nkeyUsage=digitalSignature,keyEncipherment\nextendedKeyUsage=serverAuth,clientAuth\nsubjectAltName=DNS:localhost,IP:127.0.0.1\n")
file(WRITE "${CERT_DIR}/client.ext"
    "basicConstraints=CA:FALSE\nkeyUsage=digitalSignature,keyEncipherment\nextendedKeyUsage=clientAuth\n")

execute_process(
    COMMAND "${OPENSSL_EXECUTABLE}" req -x509 -newkey rsa:2048 -nodes -sha256
        -days 3650 -subj "/CN=Gateway Test CA"
        -addext "basicConstraints=critical,CA:TRUE"
        -addext "keyUsage=critical,keyCertSign,cRLSign"
        -keyout ca.key -out ca.crt
    WORKING_DIRECTORY "${CERT_DIR}"
    COMMAND_ERROR_IS_FATAL ANY
)

foreach(role IN ITEMS server client)
    if(role STREQUAL "server")
        set(common_name localhost)
    else()
        set(common_name boost-grpc-client)
    endif()
    execute_process(
        COMMAND "${OPENSSL_EXECUTABLE}" req -new -newkey rsa:2048 -nodes -sha256
            -subj "/CN=${common_name}" -keyout "${role}.key" -out "${role}.csr"
        WORKING_DIRECTORY "${CERT_DIR}"
        COMMAND_ERROR_IS_FATAL ANY
    )
    execute_process(
        COMMAND "${OPENSSL_EXECUTABLE}" x509 -req -sha256 -days 3650
            -in "${role}.csr" -CA ca.crt -CAkey ca.key -CAcreateserial
            -extfile "${role}.ext" -out "${role}.crt"
        WORKING_DIRECTORY "${CERT_DIR}"
        COMMAND_ERROR_IS_FATAL ANY
    )
endforeach()

file(REMOVE "${CERT_DIR}/ca.key" "${CERT_DIR}/ca.srl"
    "${CERT_DIR}/server.csr" "${CERT_DIR}/server.ext"
    "${CERT_DIR}/client.csr" "${CERT_DIR}/client.ext")

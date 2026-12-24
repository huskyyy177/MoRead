file(MAKE_DIRECTORY "${ICONSET}")
foreach(size IN ITEMS 16 32 128 256 512)
    math(EXPR retina "${size} * 2")
    execute_process(COMMAND /usr/bin/sips -z ${size} ${size} "${SOURCE}" --out "${ICONSET}/icon_${size}x${size}.png"
        OUTPUT_QUIET COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND /usr/bin/sips -z ${retina} ${retina} "${SOURCE}" --out "${ICONSET}/icon_${size}x${size}@2x.png"
        OUTPUT_QUIET COMMAND_ERROR_IS_FATAL ANY)
endforeach()
execute_process(COMMAND /usr/bin/iconutil -c icns "${ICONSET}" -o "${OUTPUT}" COMMAND_ERROR_IS_FATAL ANY)

# Instrucciones de compilación de la carpeta src/ (las usa ESP-IDF).
# Este archivo lo generó PlatformIO automáticamente.

# Se compilan todos los archivos que haya dentro de src/.
FILE(GLOB_RECURSE app_sources ${CMAKE_SOURCE_DIR}/src/*.*)

# Se registran como el programa principal.
idf_component_register(SRCS ${app_sources})

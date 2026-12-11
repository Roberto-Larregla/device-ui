# T-Field UI (https://github.com/Roberto-Larregla/t-field-ui): the interface TFieldView shows.
# -DTFIELD_UI_DIR=<path> builds a local checkout instead of the pinned version.
if(TFIELD_UI_DIR)
    set(tfieldui_SOURCE_DIR ${TFIELD_UI_DIR})
else()
    message(STATUS "Fetching T-Field UI ...")
    FetchContent_Declare(
        TFieldUI
        GIT_REPOSITORY "https://github.com/Roberto-Larregla/t-field-ui"
        GIT_TAG  0982d603b515ac4842c0c39c13e87f97aa2e7836 # same as library.json
        SOURCE_SUBDIR none # only the sources; its own CMake project is the simulator
    )
    FetchContent_MakeAvailable(TFieldUI)
endif()
file(GLOB TFIELD_SOURCES ${tfieldui_SOURCE_DIR}/src/*.cpp ${tfieldui_SOURCE_DIR}/fonts/*.c)
include_directories(${tfieldui_SOURCE_DIR}/include)

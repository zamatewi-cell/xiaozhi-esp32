# The following lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.16)

# Add this line to disable the specific warning
add_compile_options(-Wno-missing-field-initializers)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# "Trim" the build. Include the minimal set of components, main, and anything it depends on.
idf_build_set_property(MINIMAL_BUILD ON)

# Minyue face-gaze tracking (module 6): reuse the vendored esp-dl 2.0.0 from
# the sibling face-recognition reference project via EXTRA_COMPONENT_DIRS.
# Keeping it out of idf_component.yml avoids a full online dependency
# re-resolution (registry access is slow/unreliable on this machine) and
# pins the HumanFaceDetectMSR01/MNP01 API used by the gaze task.
# For standalone clones, point this at any local esp-dl 2.0.0 checkout.
if(NOT EXISTS "D:/code/05-esp32/day08/03-human_face_recognition/components/esp-dl/CMakeLists.txt")
    message(WARNING "esp-dl 2.0.0 not found at the expected sibling path; "
                    "CONFIG_MINYUE_FACE_GAZE builds will fail. Adjust EXTRA_COMPONENT_DIRS.")
endif()
list(APPEND EXTRA_COMPONENT_DIRS "D:/code/05-esp32/day08/03-human_face_recognition/components/esp-dl")

set(PROJECT_VER "2.4.2")
project(xiaozhi)

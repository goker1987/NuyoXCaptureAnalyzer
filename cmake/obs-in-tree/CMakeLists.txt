# Build against the actual OBS source tree (same Qt and libobs ABI).
find_package(Qt6 REQUIRED COMPONENTS Widgets)
add_library(nuyox-capture-analyzer MODULE ../../src/plugin.cpp)
target_compile_features(nuyox-capture-analyzer PRIVATE cxx_std_17)
target_link_libraries(nuyox-capture-analyzer PRIVATE OBS::libobs OBS::obs-frontend-api Qt6::Widgets)
set_target_properties(nuyox-capture-analyzer PROPERTIES PREFIX "" OUTPUT_NAME "nuyox-capture-analyzer")

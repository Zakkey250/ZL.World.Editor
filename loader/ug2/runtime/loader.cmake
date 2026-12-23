target_sources(FRSWorldLoader PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/WorldPages.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/LoaderPages.cpp")
target_include_directories(FRSWorldLoader PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

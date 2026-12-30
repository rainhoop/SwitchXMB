# Sources shared by the .nro and the Linux test harness.
set(XMB_ROOT "${CMAKE_CURRENT_LIST_DIR}")
set(XMB_SRC "${XMB_ROOT}/src")
set(XMB_VERSION 1.16.10)
set(XMB_REPOSITORY "rainhoop/SwitchXMB")  # where updates come from, on GitHub

# Every shader is compiled into the binary as a string constant.
foreach(shader
    fullscreen.vert gradient.frag silk.vert silk.frag quad.vert texture.frag
    text.frag rounded_rect.vert rounded_rect.frag glass.frag glass_icon.frag blur.frag smooth.frag video.frag
    scene.vert scene.frag)
  string(REPLACE ".vert" "_VERTEX_SHADER" name "${shader}")
  string(REPLACE ".frag" "_FRAGMENT_SHADER" name "${name}")
  string(TOUPPER "${name}" name)
  file(READ "${XMB_ROOT}/shaders/${shader}" ${name})
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${XMB_ROOT}/shaders/${shader}")
endforeach()
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/generated")
configure_file("${XMB_SRC}/shaders.hpp.in"
  "${CMAKE_BINARY_DIR}/generated/xmb_shaders.hpp" @ONLY)

set(XMB_SOURCES
  "${XMB_SRC}/launcher/launcher_impl.cpp"
  "${XMB_SRC}/launcher/library.cpp"
  "${XMB_SRC}/launcher/roms.cpp"
  "${XMB_SRC}/launcher/settings.cpp"
  "${XMB_SRC}/launcher/theme.cpp"
  "${XMB_SRC}/launcher/text.cpp"
  "${XMB_SRC}/launcher/p3t.cpp"
  "${XMB_SRC}/launcher/scene.cpp"
  "${XMB_SRC}/launcher/scene_script.cpp"
  "${XMB_SRC}/launcher/audio.cpp"
  "${XMB_SRC}/launcher/music.cpp"
  "${XMB_SRC}/launcher/video.cpp"
  "${XMB_SRC}/launcher/wallpaper_engine.cpp"
  "${XMB_SRC}/maxmb/content.cpp"
  "${XMB_SRC}/log.cpp"
  "${XMB_ROOT}/home/install.cpp"
  "${XMB_ROOT}/home/jukebox.cpp"
  "${XMB_SRC}/image_file.cpp"
  "${XMB_SRC}/image_texture.cpp"
  "${XMB_SRC}/text_renderer.cpp"
  "${XMB_SRC}/quad_batch.cpp"
  "${XMB_SRC}/render_gles.cpp"
  "${XMB_ROOT}/third_party/puff/puff.c"
)
set(XMB_MODULES
  "${XMB_SRC}/render.cppm"
  "${XMB_SRC}/launcher/launcher.cppm"
)

function(xmb_target_options target)
  target_compile_features(${target} PRIVATE cxx_std_23)
  target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic
    $<$<COMPILE_LANGUAGE:CXX>:-fmodules-ts>)
  target_compile_definitions(${target} PRIVATE XMB_VERSION="${XMB_VERSION}"
    XMB_REPOSITORY="${XMB_REPOSITORY}")
  target_include_directories(${target} PRIVATE "${CMAKE_BINARY_DIR}/generated"
    "${XMB_SRC}" "${XMB_ROOT}/home" "${XMB_ROOT}/third_party/puff")
endfunction()

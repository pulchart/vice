# The tools to build VICE, the Makefile runs the build in it
FROM registry.fedoraproject.org/fedora:45
RUN dnf -y --setopt=install_weak_deps=False install \
      gcc gcc-c++ make autoconf automake libtool flex bison byacc dos2unix xa texinfo perl python3 \
      file which rsync diffutils findutils pkgconf-pkg-config \
      zlib-devel libpng-devel giflib-devel libcurl-devel alsa-lib-devel pulseaudio-libs-devel \
      gtk3-devel glew-devel libevdev-devel fontconfig-devel gettext-devel xdg-utils unzip \
      SDL2-devel SDL2_image-devel dosfstools mtools cppcheck \
    && dnf clean all

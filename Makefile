# Build VICE in a container: make, make headless, make gtk3 or make sdl2
# Test the headless build: make test
# Static analysis of the sources that only this fork has: make check
#
# The sources are copied to obj/, so the files that autogen.sh and configure
# create stay out of the repository. The result is in dist/. A build starts from
# the beginning after a change of this file or of the Containerfile, and after
# a source was removed.

IMAGE  = localhost/vice-build
JOBS  ?= $(shell nproc)
UIS    = headless gtk3 sdl2

CONFIGURE = --disable-arch --disable-html-docs --disable-pdf-docs
headless: CONFIGURE += --enable-headlessui --without-pulse --without-alsa --without-libcurl
gtk3:     CONFIGURE += --enable-gtk3ui --with-pulse --with-alsa
sdl2:     CONFIGURE += --enable-sdl2ui --with-pulse --with-alsa

RUN = podman run --rm --security-opt label=disable -v "$(CURDIR):$(CURDIR)" -w "$(CURDIR)"

all: $(UIS)

image:
	podman build -q -t $(IMAGE) -f Containerfile .

$(UIS): image
	mkdir -p obj
	cd vice && find . ! -type d | LC_ALL=C sort > ../obj/$@.new
	[ obj/$@/Makefile -nt Makefile ] && [ obj/$@/Makefile -nt Containerfile ] && \
	  [ -z "$$(LC_ALL=C comm -23 obj/$@.files obj/$@.new)" ] || rm -rf obj/$@ dist/$@
	mv obj/$@.new obj/$@.files
	rsync -rlpc vice/ obj/$@/
	$(RUN)/obj/$@ $(IMAGE) sh -ec '[ -x configure ] || ./autogen.sh; \
	  [ -f Makefile ] || ./configure --prefix="$(CURDIR)/dist/$@" $(CONFIGURE); \
	  make -j$(JOBS); make install'

# renovate: datasource=github-releases depName=pulchart/sd2iec
SD2IEC_VERSION = 1.208.3
BOARDS = larsp,larsp-lcd,larsp-oled,evo2,evo2-lcd,evo2-oled,plus,sw1,sw2,petSD+,cbmSDmini

obj/firmware: Makefile
	rm -rf $@.new && mkdir -p $@.new
	cd $@.new && curl -sSfL --remote-name-all \
	  "https://github.com/pulchart/sd2iec/releases/download/$(SD2IEC_VERSION)%2Blcd/sd2iec-$(SD2IEC_VERSION)-jpu-m1284p-{$(BOARDS)}.bin"
	rm -rf $@ && mv $@.new $@ && touch $@

test: headless obj/firmware
	$(RUN) $(IMAGE) python3 -B -m unittest discover -v -s tests

OWN = $(addprefix src/drive/iec/,sd2iec.c sd2iec-board.c)
INCLUDES = -Isrc -Isrc/arch/headless -Isrc/arch/shared -Isrc/drive -Isrc/drive/iec -Isrc/core -Isrc/core/rtc \
	-Isrc/lib/p64 -Isrc/monitor

check: headless
	$(RUN)/obj/headless $(IMAGE) sh -ec 'cppcheck --quiet --error-exitcode=1 --inline-suppr --std=c99 \
	    --enable=warning,performance,portability --suppress=missingIncludeSystem --check-level=exhaustive \
	    --template=gcc -DHAVE_CONFIG_H --suppress="*:src/*.h" $(INCLUDES) $(OWN); \
	  for file in $(OWN); do gcc -std=gnu99 -O2 -W -Wall -Wextra -Wshadow \
	    -Wmissing-prototypes -Werror -fanalyzer -DHAVE_CONFIG_H $(INCLUDES) -c $$file -o /dev/null; done'

clean:
	rm -rf obj dist

.PHONY: all image test check clean $(UIS)

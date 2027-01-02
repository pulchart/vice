# Build VICE in a container: make, make headless or make gtk3
# Test the headless build: make test
#
# The sources are copied to obj/, so the files that autogen.sh and configure
# create stay out of the repository. The result is in dist/. A build starts from
# the beginning after a change of this file or of the Containerfile, and after
# a source was removed.

IMAGE  = localhost/vice-build
JOBS  ?= $(shell nproc)
UIS    = headless gtk3

CONFIGURE = --disable-arch --disable-html-docs --disable-pdf-docs
headless: CONFIGURE += --enable-headlessui --without-pulse --without-alsa --without-libcurl
gtk3:     CONFIGURE += --enable-gtk3ui --with-pulse --with-alsa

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

test: headless
	$(RUN) $(IMAGE) python3 -B -m unittest discover -v -s tests

clean:
	rm -rf obj dist

.PHONY: all image test clean $(UIS)

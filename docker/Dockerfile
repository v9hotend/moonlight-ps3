# PS3 build image: hldtux/ps3dev (ps3toolchain GCC 13 + PSL1GHT + libvdec), plus:
#  - NVIDIA's Cg library, which PSL1GHT's shader compiler (cgcomp) loads at run time;
#  - PSL1GHT's PPU libraries rebuilt from a pinned upstream commit. The image ships an
#    old librsx whose rsxContextCallback has no "memory"/volatile-register clobbers, so
#    the compiler reuses a stale context->current after the command buffer wraps
#    (hangs on real hardware and in RPCS3 after ~500 frames).
# Pinned by digest so builds are reproducible; update deliberately.
FROM hldtux/ps3dev@sha256:cc068592f01d3bd0314776af21c63b12d3f1cf451fc3d81eeb7f6f490b30f231
ARG PSL1GHT_COMMIT=045c225d176f381cae4484b867ce1f21907c2e86
ENV PS3DEV=/usr/local/ps3dev PSL1GHT=/usr/local/ps3dev
ENV PATH=$PATH:/usr/local/ps3dev/bin:/usr/local/ps3dev/ppu/bin:/usr/local/ps3dev/spu/bin
RUN sed -i 's/^Components: main$/Components: main contrib non-free/' /etc/apt/sources.list.d/debian.sources \
 && apt-get update \
 && apt-get install -y --no-install-recommends libcg git ca-certificates \
 && rm -rf /var/lib/apt/lists/*
RUN git clone https://github.com/ps3dev/PSL1GHT.git /tmp/psl1ght \
 && cd /tmp/psl1ght && git checkout -q "$PSL1GHT_COMMIT" \
 && make install-ctrl \
 && make -C ppu install \
 && cd / && rm -rf /tmp/psl1ght

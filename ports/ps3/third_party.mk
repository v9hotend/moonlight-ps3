# Builds the third-party libraries for the PS3 PPU as static archives in build/tp/lib:
#   libmbedcrypto.a libmbedx509.a libmbedtls.a  (mbedTLS 3.6, PSA crypto)
#   libexpat.a                                  (XML for pairing / server info)
#   libmoonlight.a                              (moonlight-common-c + enet + nanors)
# Run from the repository root inside the build container (docker/build.sh does this).

include $(PSL1GHT)/ppu_rules

.DEFAULT_GOAL := all

TP    := third_party
PORT  := ports/ps3
OUT   := build/tp
LIB   := $(OUT)/lib

COMMON_CFLAGS := -O2 -mcpu=cell $(MACHDEP) $(LIBPSL1GHT_INC) -I$(PORT) -std=gnu11 -Wall

# ---- mbedTLS ----
MBED_CFLAGS := $(COMMON_CFLAGS) -I$(TP)/mbedtls/include -I$(TP)/mbedtls/library \
               '-DMBEDTLS_USER_CONFIG_FILE="mbedtls_user_config.h"' -Wno-unused-function
MBED_CRYPTO := $(filter-out $(addprefix $(TP)/mbedtls/library/,net_sockets.c timing.c x509%.c ssl%.c debug.c pkcs7.c mps_%.c),\
               $(wildcard $(TP)/mbedtls/library/*.c))
MBED_X509   := $(wildcard $(TP)/mbedtls/library/x509*.c) $(TP)/mbedtls/library/pkcs7.c
MBED_TLS    := $(wildcard $(TP)/mbedtls/library/ssl*.c) $(TP)/mbedtls/library/debug.c

# ---- expat ----
EXPAT_CFLAGS := $(COMMON_CFLAGS) -include $(PORT)/expat_config.h -DHAVE_EXPAT_CONFIG_H -DXML_STATIC -I$(TP)/libexpat/expat/lib
EXPAT_SRC    := $(addprefix $(TP)/libexpat/expat/lib/,xmlparse.c xmlrole.c xmltok.c xcs.c random_arc4random_buf.c)

# ---- Opus (float build; the decoder is what we use) ----
OPUS := $(TP)/opus
OPUS_CFLAGS := $(COMMON_CFLAGS) -DOPUS_BUILD -DVAR_ARRAYS -DHAVE_LRINTF -DHAVE_LRINT \
               -I$(OPUS)/include -I$(OPUS)/celt -I$(OPUS)/silk -I$(OPUS)/silk/float -Wno-unused-function
# Opus lists its sources in .mk files; include LF-normalized copies (git may check out CRLF).
$(OUT)/opus_sources.mk: $(OPUS)/celt_sources.mk $(OPUS)/silk_sources.mk $(OPUS)/opus_sources.mk
	@mkdir -p $(dir $@)
	@for f in $^; do sed 's/\r$$//' $$f; echo; done > $@   # blank line: a list may end in '\'
-include $(OUT)/opus_sources.mk
OPUS_SRC := $(addprefix $(OPUS)/,$(CELT_SOURCES) $(SILK_SOURCES) $(SILK_SOURCES_FLOAT) \
                                 $(OPUS_SOURCES) $(OPUS_SOURCES_FLOAT))

# ---- moonlight-common-c, enet, nanors ----
# Built from a copy with ports/ps3/patches/moonlight-common-c.patch applied, so the
# submodule stays pristine.
MLC_ORIG  := $(TP)/moonlight-common-c
MLC       := $(OUT)/src/moonlight-common-c
MLC_PATCH := $(PORT)/patches/moonlight-common-c.patch
MLC_STAMP := $(MLC)/.patched
MLC_CFLAGS := $(COMMON_CFLAGS) -include $(PORT)/ps3_compat.h -I$(PORT)/include \
              -I$(MLC)/src -I$(MLC)/enet/include -I$(MLC)/nanors -I$(MLC)/nanors/deps \
              -I$(MLC)/nanors/deps/obl -I$(TP)/mbedtls/include -I$(TP)/libexpat/expat/lib \
              '-DMBEDTLS_USER_CONFIG_FILE="mbedtls_user_config.h"' \
              -DUSE_MBEDTLS -DXML_STATIC -DNDEBUG -DHAS_SOCKLEN_T \
              -Wno-unused-parameter -Wno-maybe-uninitialized
MLC_SRC := $(patsubst $(MLC_ORIG)/%,$(MLC)/%,$(wildcard $(MLC_ORIG)/src/*.c)) \
           $(addprefix $(MLC)/enet/,callbacks.c compress.c host.c list.c packet.c peer.c protocol.c unix.c) \
           $(MLC)/nanors/rs.c $(MLC)/nanors/deps/obl/oblas_common.c $(MLC)/nanors/deps/obl/oblas_lite.c

# PS3 shims (getaddrinfo, RNG, ms clock, ...). Its own archive so it can be linked last:
# mbedTLS, expat and moonlight-common-c all call into it.
COMPAT_SRC := $(PORT)/ps3_compat.c

$(MLC_STAMP): $(MLC_PATCH) $(wildcard $(MLC_ORIG)/src/*.c $(MLC_ORIG)/src/*.h)
	@echo "PATCH moonlight-common-c"
	@rm -rf $(MLC) && mkdir -p $(dir $(MLC))
	@cp -r $(MLC_ORIG) $(MLC)
	@find $(MLC) -name '*.[ch]' -exec sed -i 's/\r$$//' {} +   # git may check out CRLF on Windows
	@cd $(MLC) && patch -s -p1 < $(CURDIR)/$(MLC_PATCH)
	@touch $@

$(MLC)/%.c: $(MLC_STAMP)
	@true

obj = $(patsubst %.c,$(OUT)/obj/%.o,$(1))

LIBS := $(LIB)/libmbedcrypto.a $(LIB)/libmbedx509.a $(LIB)/libmbedtls.a $(LIB)/libexpat.a $(LIB)/libmoonlight.a \
        $(LIB)/libopus.a $(LIB)/libps3compat.a

all: $(LIBS)

$(LIB)/libmbedcrypto.a: $(call obj,$(MBED_CRYPTO))
$(LIB)/libmbedx509.a:   $(call obj,$(MBED_X509))
$(LIB)/libmbedtls.a:    $(call obj,$(MBED_TLS))
$(LIB)/libexpat.a:      $(call obj,$(EXPAT_SRC))
$(LIB)/libmoonlight.a:  $(call obj,$(MLC_SRC))
$(LIB)/libps3compat.a:  $(call obj,$(COMPAT_SRC))
$(LIB)/libopus.a:       $(call obj,$(OPUS_SRC))

$(LIBS):
	@mkdir -p $(dir $@)
	@rm -f $@
	@echo "AR  $(notdir $@)"
	@$(AR) rcs $@ $^

$(OUT)/obj/$(TP)/mbedtls/%.o: $(TP)/mbedtls/%.c $(PORT)/mbedtls_user_config.h
	@mkdir -p $(dir $@)
	@echo "CC  $<"
	@$(CC) $(MBED_CFLAGS) -c $< -o $@

$(OUT)/obj/$(OPUS)/%.o: $(OPUS)/%.c
	@mkdir -p $(dir $@)
	@echo "CC  $<"
	@$(CC) $(OPUS_CFLAGS) -c $< -o $@

$(OUT)/obj/$(TP)/libexpat/%.o: $(TP)/libexpat/%.c $(PORT)/expat_config.h
	@mkdir -p $(dir $@)
	@echo "CC  $<"
	@$(CC) $(EXPAT_CFLAGS) -c $< -o $@

$(OUT)/obj/$(MLC)/%.o: $(MLC)/%.c $(MLC_STAMP) $(PORT)/ps3_compat.h
	@mkdir -p $(dir $@)
	@echo "CC  $<"
	@$(CC) $(MLC_CFLAGS) -c $< -o $@

$(OUT)/obj/$(PORT)/%.o: $(PORT)/%.c $(PORT)/ps3_compat.h
	@mkdir -p $(dir $@)
	@echo "CC  $<"
	@$(CC) $(MLC_CFLAGS) -c $< -o $@

clean:
	rm -rf $(OUT)

.PHONY: all clean

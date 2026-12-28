
all:
	$(MAKE) -C lib
	$(MAKE) -C webc
	$(MAKE) -C base
	$(MAKE) -C base_ecewo
	$(MAKE) -C base_imgui
	$(MAKE) -C base_nanovg
	$(MAKE) -C base_nuklear
	$(MAKE) -C base_raylib
	$(MAKE) -C base_sokol
	$(MAKE) -C base_sqlite
	$(MAKE) -C base_raven
	$(MAKE) -C base_raven_sqlite
	$(MAKE) -C base_cui
	$(MAKE) -C base_cui_sqlite
	$(MAKE) -C basevis

# The libraries' tests: lib/, and webc (fails if webc.h is stale, then runs
# its native, TLS and browser tests as available; see webc/README.md).
test:
	$(MAKE) -C lib test
	$(MAKE) -C webc check-h test

.PHONY: all test clean

clean:
	$(MAKE) -C lib clean
	$(MAKE) -C webc clean
	$(MAKE) -C base clean
	$(MAKE) -C base_ecewo clean
	$(MAKE) -C base_imgui clean
	$(MAKE) -C base_nanovg clean
	$(MAKE) -C base_nuklear clean
	$(MAKE) -C base_raylib clean
	$(MAKE) -C base_sqlite clean
	$(MAKE) -C base_raven clean
	$(MAKE) -C base_raven_sqlite clean
	$(MAKE) -C base_cui clean
	$(MAKE) -C base_cui_sqlite clean
	$(MAKE) -C basevis clean


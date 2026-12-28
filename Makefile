SUBDIRS = lib webc base base_raylib base_sokol base_sqlite base_cui base_cui_sqlite basevis

all:
	for d in $(SUBDIRS); do $(MAKE) -C $$d || exit 1; done

# The libraries' tests: lib/, and webc (fails if webc.h is stale, then runs
# its native, TLS and browser tests as available; see webc/README.md).
test:
	$(MAKE) -C lib test
	$(MAKE) -C webc check-h test

clean:
	for d in $(SUBDIRS); do $(MAKE) -C $$d clean; done

.PHONY: all test clean

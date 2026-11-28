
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


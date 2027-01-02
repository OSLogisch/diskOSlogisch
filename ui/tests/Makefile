# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 diskOS contributors
# Off-device host tests for diskOS pure-logic modules (arch#5 harness).
# Native x86-64 build with sanitizers + CFG_* paths pointed at a temp dir. Does NOT touch the
# device build (separate dir, separate Makefile). Run: make -C tests run
CC ?= cc
CFLAGS := -g -O1 -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
TDIR := /tmp/diskos_cfgtest
DEFS := -DCFG_PATH='"$(TDIR)/diskos.conf"' -DCFG_DIR='"$(TDIR)"' \
        -DLEGACY_CONF='"$(TDIR)/nolegacy1"' -DLEGACY_SWIPE='"$(TDIR)/nolegacy2"'

config_test: ../config.c config_test.c ../config.h ../bt_shortcuts.h ../music_order.h ../menu_backdrop.h
	$(CC) $(CFLAGS) $(DEFS) -I.. ../config.c config_test.c -o $@

ui_wake_test: ../ui_wake.c ../ui_wake.h ../idle_view_work.h ui_wake_test.c
	$(CC) $(CFLAGS) -Werror -pthread ui_wake_test.c -o $@

playstate_test: ../playstate.c playstate_test.c ../playstate.h
	$(CC) $(CFLAGS) -I.. ../playstate.c playstate_test.c -o $@

immersive_scrub_test: immersive_scrub_test.c ../player_gestures.h ../immersive_scrub.h
	$(CC) $(CFLAGS) -Werror $< -lm -o $@

immersive_vinyl_test: immersive_vinyl_test.c ../immersive_vinyl.h
	$(CC) $(CFLAGS) -Werror $< -lm -o $@

albumwall_round_test: albumwall_round_test.c ../albumwall_round.h ../albumwall_layout.h
	$(CC) $(CFLAGS) -Werror $< -o $@

playlist_cover_test: playlist_cover_test.c ../playlist_cover.h
	$(CC) $(CFLAGS) -Werror $< -o $@

local_queue_test: ../local_queue.c ../local_queue.h local_queue_test.c
	$(CC) $(CFLAGS) -Werror -I.. ../local_queue.c local_queue_test.c -lsqlite3 -o $@

local_queue_bridge_test: ../local_queue_bridge.c ../local_queue_bridge.h ../local_queue.h local_queue_bridge_test.c
	$(CC) $(CFLAGS) -Werror -I.. ../local_queue_bridge.c local_queue_bridge_test.c -lsqlite3 -o $@

local_queue_slot_test: ../local_queue_slot.c ../local_queue_slot.h ../local_queue_bridge.c ../local_queue_bridge.h local_queue_slot_test.c ../local_queue_stock_order.h
	$(CC) $(CFLAGS) -Werror -I.. ../local_queue_slot.c ../local_queue_bridge.c local_queue_slot_test.c -lsqlite3 -o $@

local_queue_controller_test: ../local_queue.c ../local_queue_bridge.c ../local_queue_slot.c ../local_queue_controller.c ../local_queue_controller.h ../local_queue.h ../local_queue_bridge.h ../local_queue_slot.h local_queue_controller_test.c ../local_queue_boundary.h ../local_queue_timing.h ../local_queue_perf.h ../local_queue_runner.h ../local_queue_stock_order.h
	$(CC) $(CFLAGS) -Werror -I.. ../local_queue.c ../local_queue_bridge.c ../local_queue_slot.c ../local_queue_controller.c local_queue_controller_test.c -pthread -lsqlite3 -o $@

local_queue_follow_test: ../local_queue_controller.c ../local_queue_bridge.c ../local_queue_slot.c ../local_queue.c ../local_queue_controller.h ../local_queue_bridge.h ../local_queue_slot.h ../local_queue.h local_queue_follow_test.c ../local_queue_boundary.h ../local_queue_timing.h ../local_queue_perf.h ../local_queue_runner.h ../local_queue_stock_order.h
	$(CC) $(CFLAGS) -Werror -I.. ../local_queue_controller.c ../local_queue_bridge.c ../local_queue_slot.c ../local_queue.c local_queue_follow_test.c -lsqlite3 -o $@

local_queue_actions_test: ../local_queue.c ../local_queue_actions.c ../local_queue_actions.h ../local_queue.h local_queue_actions_test.c
	$(CC) $(CFLAGS) -Werror -I.. ../local_queue.c ../local_queue_actions.c local_queue_actions_test.c -lsqlite3 -o $@

menu_row_layout_test: menu_row_layout_test.c ../menu_row_layout.h
	$(CC) $(CFLAGS) -Werror $< -o $@

local_queue_live_test: local_queue_live_test.c ../local_queue_live.h ../local_queue_bridge.h
	$(CC) $(CFLAGS) -Werror $< -o $@

local_queue_mode_test: local_queue_mode_test.c ../local_queue_mode.h
	$(CC) $(CFLAGS) -Werror $< -o $@

local_queue_epoch_test: local_queue_epoch_test.c ../local_queue_epoch.h
	$(CC) $(CFLAGS) -Werror $< -o $@

local_queue_lease_test: local_queue_lease_test.c ../local_queue_lease.h ../reserved_slot_gate.h ../local_queue_controller.h
	$(CC) $(CFLAGS) -Werror $< -o $@

reserved_slot_gate_test: reserved_slot_gate_test.c ../reserved_slot_gate.h
	$(CC) $(CFLAGS) -Werror -pthread $< -o $@

local_queue_boundary_test: local_queue_boundary_test.c ../local_queue_boundary.h ../local_queue_controller.h ../local_queue_slot.h ../local_queue_bridge.h ../local_queue.h ../local_queue_timing.h
	$(CC) $(CFLAGS) -Werror $< -o $@

local_queue_watch_test: local_queue_watch_test.c ../local_queue_watch.h ../local_queue_live.h ../local_queue_bridge.h ../local_queue.h ../local_queue_timing.h
	$(CC) $(CFLAGS) -Werror $< -o $@

local_queue_perf_test: local_queue_perf_test.c ../local_queue_perf.h ../local_queue_bridge.h ../local_queue.h ../local_queue_timing.h
	$(CC) $(CFLAGS) -Werror $< -o $@

blackjack_test: blackjack_test.c ../blackjack_game.h
	$(CC) $(CFLAGS) -Werror $< -o $@

listening_stats_test: listening_stats_test.c ../listening_stats_logic.h ../listening_stats_store.h
	$(CC) $(CFLAGS) -Werror $< -lsqlite3 -o $@

release_type_test: release_type_test.c ../release_type.c ../release_type.h ../release_tag_key.h ../flac_marker.h ../audiodur.h
	$(CC) $(CFLAGS) -Werror ../release_type.c $< -o $@

release_catalog_test: release_catalog_test.c ../release_catalog.c ../release_catalog.h ../release_type.c ../release_type.h ../release_tag_key.h ../flac_marker.h ../audiodur.h ../release_identity.h
	$(CC) $(CFLAGS) -Werror -D_GNU_SOURCE -DRC_TEST -DRC_CACHE_PATH='"/tmp/diskos-release-catalog-cache-test.db"' -DRC_DB_PATH='"/tmp/diskos-release-catalog-test.db"' ../release_catalog.c ../release_type.c $< -pthread -lsqlite3 -o $@

scanner_rescan_kind_test: scanner_rescan_kind_test.c ../release_catalog.h ../release_type.h ../release_tag_key.h ../release_catalog.c ../release_type.c ../flac_marker.h ../scanner.c ../scanner.h ../library.h ../audiodur.h ../sdio.h ../ipc.h ../release_identity.h
	$(CC) $(CFLAGS) -Werror -D_GNU_SOURCE -DDB_PATH='"/tmp/diskos-manual-scan-test.db"' -DRC_DB_PATH=DB_PATH -DRC_CACHE_PATH='"/tmp/diskos-manual-scan-tags.db"' -DSCAN_ROOT='"/tmp/diskos-manual-scan-root"' ../scanner.c ../release_catalog.c ../release_type.c $< -pthread -Wl,--wrap=stat -lsqlite3 -o $@

artist_online_test: artist_online_test.c ../artist_online.c ../artist_online.h ../procrun.c ../procrun.h ../jsmn.h
	$(CC) $(CFLAGS) -Werror -D_GNU_SOURCE -pthread artist_online_test.c ../artist_online.c ../procrun.c -o $@
artist_page_logic_test: artist_page_logic_test.c ../artist_page_logic.h ../musicdb.h
	$(CC) $(CFLAGS) -Werror $< -o $@

.PHONY: run clean
bt_observe_test: bt_observe_test.c ../bt_codec_observe.c ../bt_codec_observe.h
	$(CC) $(CFLAGS) -Werror -I.. $< ../bt_codec_observe.c -o $@

MBED := ../third_party/mbedtls-3.6.7
artstore_blob_test: artstore_blob_test.c ../artstore.c ../artquota.h ../artmigrate.h
	$(CC) $(CFLAGS) -ffunction-sections -fdata-sections -Wl,--gc-sections -I.. -I$(MBED)/include $< $(MBED)/library/sha256.c $(MBED)/library/platform_util.c -lsqlite3 -o $@

queue_ipc_test: queue_ipc_test.c ../ipc.c ../ipc.h ../local_queue_epoch.h
	$(CC) $(CFLAGS) -ffunction-sections -fdata-sections -Wl,--gc-sections -I.. $< -pthread -o $@

run: queue_ipc_test artstore_blob_test bt_observe_test ui_wake_test artist_online_test artist_page_logic_test release_catalog_test scanner_rescan_kind_test release_type_test listening_stats_test blackjack_test local_queue_mode_test local_queue_epoch_test local_queue_lease_test local_queue_perf_test local_queue_watch_test local_queue_boundary_test reserved_slot_gate_test local_queue_follow_test local_queue_live_test menu_row_layout_test config_test playstate_test immersive_scrub_test immersive_vinyl_test albumwall_round_test playlist_cover_test local_queue_test local_queue_bridge_test local_queue_slot_test local_queue_controller_test local_queue_actions_test
	./queue_ipc_test
	./artstore_blob_test
	./artist_online_test
	./artist_page_logic_test
	./release_catalog_test
	./scanner_rescan_kind_test
	./release_type_test
	./listening_stats_test
	./blackjack_test
	./local_queue_mode_test
	./bt_observe_test
	./local_queue_epoch_test
	./local_queue_lease_test
	./local_queue_perf_test
	./local_queue_watch_test
	./local_queue_boundary_test
	./reserved_slot_gate_test
	./local_queue_follow_test
	./local_queue_live_test
	./menu_row_layout_test
	./ui_wake_test
	./config_test
	@echo "--- playstate ---"
	./playstate_test
	@echo "--- immersive scrub / vinyl ---"
	./immersive_scrub_test
	./immersive_vinyl_test
	@echo "--- album wall rounded covers ---"
	./albumwall_round_test
	./playlist_cover_test
	./local_queue_test
	./local_queue_bridge_test
	./local_queue_slot_test
	./local_queue_controller_test
	./local_queue_actions_test

clean:
	rm -rf .touch-build
	rm -f queue_ipc_test artstore_blob_test bt_observe_test ui_wake_test artist_online_test artist_page_logic_test release_catalog_test scanner_rescan_kind_test release_type_test listening_stats_test blackjack_test local_queue_mode_test local_queue_epoch_test local_queue_lease_test local_queue_perf_test local_queue_watch_test local_queue_boundary_test reserved_slot_gate_test local_queue_follow_test local_queue_live_test menu_row_layout_test config_test playstate_test immersive_scrub_test immersive_vinyl_test albumwall_round_test playlist_cover_test local_queue_test local_queue_bridge_test local_queue_slot_test local_queue_controller_test local_queue_actions_test

# Real native LVGL input harness; kept separate from lightweight logic tests.
TOUCH_DIR := .touch-build
TOUCH_SRCS := $(sort $(shell find ../lvgl/src -name '*.c'))
TOUCH_OBJS := $(patsubst ../lvgl/src/%.c,$(TOUCH_DIR)/%.o,$(TOUCH_SRCS))
TOUCH_FLAGS := -std=gnu11 -O0 -g -D_GNU_SOURCE -DLV_CONF_INCLUDE_SIMPLE -I.. -I../lvgl/.. -ffunction-sections -fdata-sections
$(TOUCH_DIR)/%.o: ../lvgl/src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(TOUCH_FLAGS) -w -c $< -o $@
$(TOUCH_DIR)/touch_test: local_queue_touch_test.c ../local_queue_drag.h ../local_queue_perf.h $(TOUCH_OBJS)
	$(CC) $(TOUCH_FLAGS) -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer $< $(TOUCH_OBJS) -Wl,--gc-sections -lm -pthread -o $@
$(TOUCH_DIR)/albumwall_pose_test: albumwall_pose_test.c ../albumwall_pose.h $(TOUCH_OBJS)
	$(CC) $(TOUCH_FLAGS) -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer $< $(TOUCH_OBJS) -Wl,--gc-sections -lm -pthread -o $@
.PHONY: touch
touch: $(TOUCH_DIR)/touch_test $(TOUCH_DIR)/albumwall_pose_test
	./$(TOUCH_DIR)/touch_test
	./$(TOUCH_DIR)/albumwall_pose_test

FEATURE_FONTS := ../font_intl_14.c $(wildcard ../font_mono_*.c ../font_dot_*.c ../font_bauh_*.c ../font_blue_*.c ../font_hifi_*.c ../font_term_*.c ../font_stone_*.c ../font_zine_*.c)
$(TOUCH_DIR)/fixture_default_palettes.h: ../tools/diskos_artdec.c ../settings.c ../home.c ../home_waveform_icon.h ../library.c ../screenmgr.c ../theme.c ../theme_kit.c ../theme.h ../ui.c ../lyrics.c fixture_default_palettes.py
	@mkdir -p $(dir $@)
	python3 fixture_default_palettes.py
$(TOUCH_DIR)/feature_screenshots: feature_screenshots.c ../home_waveform_icon.h ../menu_backdrop.h ../player_gestures.h ../feature_contrast.h ../lyrics_backdrop.h ../lyrics_view_state.h ../lrc.h ../lyrics.c ../immersive_scrub.h ../immersive_vinyl.h ../artist_page.c ../blackjack.c ../blackjack_suits.h ../blackjack_type.h ../listening_stats.c ../listening_stats_store.h ../apps.c ../bt_shortcuts.h ../bt_shortcut_icons.h ../font_icons_20.c ../theme_defs.c ../theme_presets.inc $(FEATURE_FONTS) $(TOUCH_DIR)/fixture_default_palettes.h $(TOUCH_OBJS)
	$(CC) $(TOUCH_FLAGS) -I$(TOUCH_DIR) $< ../theme_defs.c ../font_icons_20.c $(FEATURE_FONTS) $(TOUCH_OBJS) -Wl,--gc-sections -lm -pthread -lsqlite3 -o $@
.PHONY: feature-screenshots
feature-screenshots: $(TOUCH_DIR)/feature_screenshots
	./$(TOUCH_DIR)/feature_screenshots
	python3 ppm_png.py

# Server preview screenshot fixture: same LVGL renderer and real source layout.
$(TOUCH_DIR)/fixture_server_ui.h: ../modes.c ../server_preview_ui.h fixture_server_ui.py
	@mkdir -p $(dir $@)
	python3 fixture_server_ui.py
$(TOUCH_DIR)/server_screenshots: server_screenshots.c ../ui_dialog.c ../server_preview_hotspot_view.h $(TOUCH_DIR)/fixture_server_ui.h $(TOUCH_DIR)/fixture_default_palettes.h $(TOUCH_OBJS)
	$(CC) $(TOUCH_FLAGS) -DDISKOS_SERVER_PREVIEW -I$(TOUCH_DIR) $< ../ui_dialog.c $(TOUCH_OBJS) -Wl,--gc-sections -lm -pthread -o $@
.PHONY: server-screenshots
server-screenshots: $(TOUCH_DIR)/server_screenshots
	./$(TOUCH_DIR)/server_screenshots
	python3 ppm_png.py

.PHONY: server-release-check
server-release-check: release_type_test release_catalog_test scanner_rescan_kind_test albumwall_round_test
	./release_type_test
	./release_catalog_test
	./scanner_rescan_kind_test
	./albumwall_round_test
	$(CC) $(CFLAGS) -Werror -D_GNU_SOURCE -DRC_TEST -DDISKOS_SERVER_PREVIEW -DRC_CACHE_PATH='"/tmp/diskos-release-catalog-preview-cache-test.db"' -DRC_DB_PATH='"/tmp/diskos-release-catalog-preview-test.db"' ../release_catalog.c ../release_type.c release_catalog_test.c -pthread -lsqlite3 -o /tmp/server-release-catalog-test
	/tmp/server-release-catalog-test

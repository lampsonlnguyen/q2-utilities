SYSROOT ?= $(HOME)/.cache/q2/sysroot
Q2_CC ?= clang
Q2_LD ?= ld.lld
CFLAGS ?= -O2 -Wall -Wextra -Werror
Q2_FLAGS = --target=mipsel-linux-gnu --sysroot="$(SYSROOT)" -march=mips32r2 -mabi=32 -mfp64 -mnan=2008 -mabs=2008 -fstack-protector-strong -D_FORTIFY_SOURCE=2 -ffunction-sections -fdata-sections
WEATHER_OBJECTS = build/q2/q2_lang.o build/q2/weather_browse.o build/q2/weather.o build/q2/http.o build/q2/art.o build/q2/crt-q2.o
MENU_OBJECTS = build/q2/menu_main.o build/q2/browse.o build/q2/weather_proxy.o build/q2/q2_lang.o build/q2/crt-q2.o
Q2_OBJECTS = build/q2/q2_lang.o build/q2/weather_proxy.o build/q2/app.o build/q2/platform_q2.o build/q2/browse.o build/q2/crt-q2.o build/q2/look.o build/q2/worldclock.o build/q2/extra_tools.o build/q2/currency.o build/q2/currency_fetch.o build/q2/metronome_audio.o build/q2/calendar_vault.o build/q2/calendar_cache.o build/q2/calendar_view.o build/q2/calendar_http.o build/q2/calendar_pair.o build/q2/calendar_sync.o
CARD = dist/.utilities
ICONS = $(CARD)/icon.png $(CARD)/icon-40.png $(CARD)/pane.png
WEATHER_ICONS = $(addprefix $(CARD)/weather/icons/,$(addsuffix .jpg,cloudy drizzle fog overcast partly rain showers snow snowshowers sunny thunder))

LANGUAGES = $(patsubst lang/%,$(CARD)/lang/%,$(wildcard lang/*.q2l))

all: dist/.utilities.zip

.PHONY: check-ringtone
check: check-ringtone

ifeq (,$(findstring -fsanitize,$(CFLAGS)))
.PHONY: check-journey-evidence
check: check-journey-evidence
check-journey-evidence: src/worldclock_data.inc
	timeout -k 10s 480s python3 -u tests/evidence.py
endif
check-ringtone: build/host/test_ringtone_probe
	./build/host/test_ringtone_probe

build/host/test_ringtone_probe: tests/test_ringtone_probe.c src/browse.c src/browse.h src/app.h src/weather_proxy.c src/weather_proxy.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -DHOST_TEST -Isrc -o $@ tests/test_ringtone_probe.c src/weather_proxy.c src/q2_lang.c

check-sysroot:
	@test -r "$(SYSROOT)/usr/include/time.h" && \
		test -r "$(SYSROOT)/usr/include/mipsel-linux-gnu/gnu/stubs-o32_hard_2008.h" && \
		test -r "$(SYSROOT)/lib/libc.so.6" && test -r "$(SYSROOT)/lib/libgcc_s.so.1" && \
		test -r "$(SYSROOT)/lib/libcurl.so.4" && \
		test -r "$(SYSROOT)/usr/include/curl/curl.h" && \
		test -r "$(SYSROOT)/lib/ld-linux-mipsn8.so.1" || { \
		echo 'Q2 sysroot is incomplete at $(SYSROOT).' >&2; \
		echo 'Run: bash tools/mksysroot.sh "Q2 Firmware V1.36.zip" "$(SYSROOT)"' >&2; exit 1; }

.PHONY: check-calendar-worker
check: check-calendar-worker
check-calendar-worker: build/host/test_calendar_worker
	./build/host/test_calendar_worker
build/host/test_calendar_worker: tests/test_calendar_worker.c src/calendar_sync.c src/calendar_pair.c src/calendar_vault.c src/calendar_cache.c src/calendar_sync.h src/calendar_http.h src/q2_app_dir.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -Isrc -o $@ tests/test_calendar_worker.c -lpthread

build/q2/%.o: src/%.c Makefile $(wildcard src/*.h) | check-sysroot
	mkdir -p $(@D)
	$(Q2_CC) $(Q2_FLAGS) $(CFLAGS) -DMETRO_AUDIO $(WEATHER_CPPFLAGS) -std=gnu11 -c $< -o $@

.PHONY: check-metronome-audio
check: check-metronome-audio
check-metronome-audio: build/host/test_metronome_audio
	./build/host/test_metronome_audio
build/host/test_metronome_audio: tests/test_metronome_audio.c src/metronome_audio.c src/metronome_audio.h src/extra_tools.c src/extra_tools.h src/converter_units.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -Isrc -o $@ tests/test_metronome_audio.c src/extra_tools.c -lm -lpthread

$(CARD)/q2-utilities: $(Q2_OBJECTS)
	mkdir -p $(@D)
	$(Q2_LD) -m elf32ltsmip -e __start --dynamic-linker /lib/ld-linux-mipsn8.so.1 \
		--image-base=0x400000 -z noexecstack --gc-sections --hash-style=sysv -s -o $@ $^ \
		"$(SYSROOT)/lib/libc.so.6" "$(SYSROOT)/lib/libm.so.6" "$(SYSROOT)/lib/libgcc_s.so.1" "$(SYSROOT)/lib/libpthread.so.0" "$(SYSROOT)/lib/libasound.so.2" "$(SYSROOT)/lib/libcurl.so.4" "$(SYSROOT)/lib/ld-linux-mipsn8.so.1"

$(CARD)/q2-utilities-menu: $(MENU_OBJECTS)
	mkdir -p $(@D)
	$(Q2_LD) -m elf32ltsmip -e __start --dynamic-linker /lib/ld-linux-mipsn8.so.1 \
		--image-base=0x400000 -z noexecstack --gc-sections --hash-style=sysv --build-id=none -s -o $@ $^ \
		"$(SYSROOT)/lib/libc.so.6" --as-needed "$(SYSROOT)/lib/libgcc_s.so.1" --no-as-needed "$(SYSROOT)/lib/ld-linux-mipsn8.so.1"

.PHONY: check-weather-sources
check: check-weather-sources
check-weather-sources: build/host/test_weather_sources
	./build/host/test_weather_sources
build/host/test_weather_sources: tests/test_weather_sources.c src/http.c src/art.c src/http.h src/art.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -DHOST -Isrc -o $@ tests/test_weather_sources.c src/http.c src/art.c -lm

$(CARD)/q2-utilities-weather: $(WEATHER_OBJECTS)
	mkdir -p $(@D)
	$(Q2_LD) -m elf32ltsmip -e __start --dynamic-linker /lib/ld-linux-mipsn8.so.1 \
		--image-base=0x400000 -z noexecstack --gc-sections --hash-style=sysv --build-id=none -s -o $@ $^ \
		"$(SYSROOT)/lib/libc.so.6" "$(SYSROOT)/lib/libm.so.6" "$(SYSROOT)/lib/libpthread.so.0" "$(SYSROOT)/lib/libgcc_s.so.1" "$(SYSROOT)/lib/libcurl.so.4" "$(SYSROOT)/lib/ld-linux-mipsn8.so.1"

.PHONY: check-weather-choice
check: check-weather-choice
check-weather-choice: build/host/test_weather_choice
	./build/host/test_weather_choice
build/host/test_weather_choice: tests/test_weather_choice.c src/weather_browse.c src/weather.c src/http.c src/art.c src/weather.h src/http.h src/art.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -DHOST -DWEATHER_INTEGRATED -o $@ tests/test_weather_choice.c src/weather.c src/http.c src/art.c -lm -lpthread src/q2_lang.c

.PHONY: check-weather-worker
check: check-weather-worker
check-weather-worker: build/host/test_weather_worker
	./build/host/test_weather_worker
build/host/test_weather_worker: tests/test_weather_worker.c src/weather_browse.c src/weather.c src/art.c src/weather.h src/http.h src/art.h src/weather_proxy.c src/weather_proxy.h src/q2_app_dir.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -DHOST -DWEATHER_INTEGRATED -Isrc -o $@ tests/test_weather_worker.c src/weather.c src/art.c -lm -lpthread src/q2_lang.c

$(CARD)/lang/%.q2l: lang/%.q2l
	mkdir -p $(@D)
	cp $< $@

.PHONY: check-languages
check: check-languages
check-languages: build/host/lang_check
	python3 tools/langpack.py check
	python3 tests/test_langpack.py
	./build/host/lang_check lang
	python3 tests/test_text_length.py
build/host/lang_check: tests/lang_check.c src/q2_lang.c src/q2_lang.h
	mkdir -p $(@D)
	cc -std=c11 -D_GNU_SOURCE -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -Isrc tests/lang_check.c src/q2_lang.c -o $@

.PHONY: check-damaged-input
check: check-damaged-input
check-damaged-input: build/host/test_damaged_input
	./build/host/test_damaged_input
DAMAGED_INPUT = src/currency.c src/calendar_view.c src/extra_tools.c src/q2_lang.c
build/host/test_damaged_input: tests/test_damaged_input.c src/http.c $(DAMAGED_INPUT) src/app.h src/http.h src/weather.h src/currency.h src/extra_tools.h src/q2_lang.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -Isrc -o $@ tests/test_damaged_input.c $(DAMAGED_INPUT) -lm

# The same samples and readers for clang's libFuzzer, which looks for damage that reaches new code. Not part of "check": it is never done, only
# stopped. Needs clang and its sanitizers (on Ubuntu: clang libclang-rt-18-dev).
FUZZ_SECONDS = 60
.PHONY: fuzz
fuzz: build/host/fuzz_damaged_input
	./build/host/fuzz_damaged_input -max_total_time=$(FUZZ_SECONDS) -timeout=10 -print_final_stats=1 -artifact_prefix=build/host/found- build/host/fuzz
build/host/fuzz_damaged_input: tests/test_damaged_input.c src/http.c $(DAMAGED_INPUT) src/app.h src/http.h src/weather.h src/currency.h src/extra_tools.h src/q2_lang.h
	mkdir -p $(@D)
	clang -O1 -g -Wall -Wextra -Werror -std=gnu11 -DFUZZ -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -Isrc -o $@ tests/test_damaged_input.c $(DAMAGED_INPUT) -lm

$(CARD)/q2app: q2app
	mkdir -p $(@D)
	cp $< $@

.PHONY: check-calendar-cache
check: check-calendar-cache
check-calendar-cache: build/host/test_calendar_cache
	./build/host/test_calendar_cache
build/host/test_calendar_cache: tests/test_calendar_cache.c src/calendar_cache.c src/calendar_cache.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -o $@ tests/test_calendar_cache.c src/calendar_cache.c

$(CARD)/run: run
	mkdir -p $(@D)
	cp $< $@
	chmod 755 $@

.PHONY: check-calendar-reply
check: check-calendar-reply
check-calendar-reply: build/host/test_calendar_reply
	./build/host/test_calendar_reply
build/host/test_calendar_reply: tests/test_calendar_reply.c src/calendar_http.c src/calendar_http.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -o $@ tests/test_calendar_reply.c

$(ICONS) &: tools/icons.py
	python3 tools/icons.py $(CARD)

.PHONY: check-calendar-credential
check: check-calendar-credential
check-calendar-credential: build/host/test_calendar_credential
	./build/host/test_calendar_credential
build/host/test_calendar_credential: tests/test_calendar_credential.c src/calendar_vault.c src/calendar_vault.h src/calendar_http.c src/calendar_http.h src/q2_app_dir.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -o $@ tests/test_calendar_credential.c

dist/.utilities.zip: $(CARD)/q2-utilities $(CARD)/q2-utilities-menu $(CARD)/q2-utilities-weather $(CARD)/q2app $(CARD)/run $(ICONS) $(WEATHER_ICONS) $(LANGUAGES)
	cd dist && rm -f .utilities.zip && zip -q .utilities.zip .utilities/q2app .utilities/q2-utilities .utilities/q2-utilities-menu .utilities/q2-utilities-weather .utilities/run .utilities/icon.png .utilities/icon-40.png .utilities/pane.png .utilities/weather/icons/*.jpg .utilities/lang/*.q2l

build/host/check: tests/check.c src/calendar_view.c src/app.c src/look.c src/worldclock.c src/extra_tools.c src/currency.c src/app.h src/look.h src/worldclock.h src/extra_tools.h src/currency.h src/converter_units.h src/font.h
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Isrc -o $@ tests/check.c src/calendar_view.c src/app.c src/look.c src/worldclock.c src/extra_tools.c src/currency.c src/q2_lang.c

build/host/test_app_logic: tests/test_app_logic.c src/app.c src/look.c src/worldclock.c src/extra_tools.c src/currency.c src/app.h src/look.h src/worldclock.h src/extra_tools.h src/currency.h src/converter_units.h src/font.h
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Isrc -o $@ tests/test_app_logic.c src/look.c src/worldclock.c src/extra_tools.c src/currency.c src/q2_lang.c

.PHONY: check-tool-language
check: check-tool-language
check-tool-language: build/host/test_tool_language
	./build/host/test_tool_language
build/host/test_tool_language: tests/test_tool_language.c src/app.c src/look.c src/worldclock.c src/extra_tools.c src/currency.c src/q2_lang.c src/q2_lang.h src/app.h src/worldclock_data.inc
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Isrc -o $@ tests/test_tool_language.c src/look.c src/worldclock.c src/extra_tools.c src/currency.c src/q2_lang.c -lm

.PHONY: check-tool-screens
check: check-tool-screens
check-tool-screens: build/host/test_tool_screens
	./build/host/test_tool_screens
build/host/test_tool_screens: tests/test_tool_screens.c src/app.c src/look.c src/worldclock.c src/extra_tools.c src/currency.c src/app.h src/look.h src/worldclock.h src/extra_tools.h src/currency.h src/converter_units.h src/font.h src/worldclock_data.inc
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Isrc -o $@ tests/test_tool_screens.c src/look.c src/worldclock.c src/extra_tools.c src/currency.c -lm src/q2_lang.c

build/host/test_look: tests/test_look.c src/look.c src/look.h
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Isrc -o $@ tests/test_look.c src/look.c

.PHONY: check-calendar-disconnect
check: check-calendar-disconnect
check-calendar-disconnect: build/host/test_calendar_disconnect
	./build/host/test_calendar_disconnect
build/host/test_calendar_disconnect: tests/test_calendar_disconnect.c src/calendar_sync.c src/calendar_cache.c src/calendar_sync.h src/calendar_cache.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -o $@ tests/test_calendar_disconnect.c -lcurl -lpthread

build/host/test_worldclock: tests/test_worldclock.c src/worldclock.c src/worldclock.h
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Isrc -o $@ tests/test_worldclock.c src/worldclock.c

.PHONY: check-calendar-pair
check: check-calendar-pair
check-calendar-pair: build/host/test_calendar_pair
	./build/host/test_calendar_pair
build/host/test_calendar_pair: tests/test_calendar_pair.c src/calendar_pair.c src/calendar_pair.h src/calendar_http.h src/calendar_vault.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -Isrc -o $@ tests/test_calendar_pair.c src/calendar_pair.c

build/host/test_extra_tools: tests/test_extra_tools.c src/extra_tools.c src/extra_tools.h src/converter_units.h
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Isrc -o $@ tests/test_extra_tools.c src/extra_tools.c

check: weather-check build/host/check build/host/test_app_logic build/host/test_look build/host/test_worldclock build/host/test_extra_tools
	./build/host/check
	./build/host/test_app_logic
	./build/host/test_look
	./build/host/test_worldclock
	./build/host/test_extra_tools
	python3 tests/test_calendar_helper.py

.PHONY: check-alarm
check: check-alarm
check-alarm: build/host/test_alarm
	./build/host/test_alarm
build/host/test_alarm: tests/test_alarm.c src/browse.c src/browse.h src/app.h src/weather_proxy.h src/q2_app_dir.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -Isrc -o $@ tests/test_alarm.c src/q2_lang.c

clean:
	rm -rf build dist src/worldclock_data.inc

.PHONY: check-menu-tools
check: check-menu-tools
check-menu-tools: build/host/test_menu_tools
	./build/host/test_menu_tools
build/host/test_menu_tools: tests/test_menu_tools.c src/browse.c src/app.c src/look.c src/worldclock.c src/extra_tools.c src/currency.c src/app.h src/browse.h src/look.h src/worldclock.h src/extra_tools.h src/currency.h src/converter_units.h src/font.h src/worldclock_data.inc src/weather_proxy.h src/q2_app_dir.h
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -DHOST_TEST -Isrc -o $@ tests/test_menu_tools.c src/look.c src/worldclock.c src/extra_tools.c src/currency.c -lm src/q2_lang.c

.PHONY: check-card-failures
check: check-card-failures
check-card-failures: build/host/test_card_failures
	./build/host/test_card_failures
build/q2/app.o build/q2/extra_tools.o build/host/test_card_failures build/host/test_extra_tools: src/card_settle.h
build/host/test_card_failures: tests/test_card_failures.c src/app.c src/look.c src/worldclock.c src/extra_tools.c src/currency.c src/app.h src/look.h src/worldclock.h src/extra_tools.h src/currency.h src/converter_units.h src/font.h src/worldclock_data.inc
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Isrc -o $@ tests/test_card_failures.c src/look.c src/worldclock.c src/extra_tools.c src/currency.c -lm src/q2_lang.c

.PHONY: all check clean check-sysroot

.PHONY: check-mksysroot
check: check-mksysroot
check-mksysroot:
	python3 tests/test_mksysroot.py

.PHONY: check-release
check: check-release
check-release:
	python3 tests/test_release_workflow.py

.PHONY: check-screenshots
check: check-screenshots
check-screenshots: src/worldclock_data.inc
	python3 tests/test_readme_screenshots.py

.PHONY: check-launcher
check: check-launcher
check-launcher:
	python3 tests/test_launcher.py


.PHONY: check-start-stop
check: check-start-stop
check-start-stop: build/host/utilities-menu build/host/weather-integrated
	python3 -B tests/test_start_stop.py $^

.PHONY: check-build-rules
check: check-build-rules
check-build-rules:
	python3 tests/test_build_rules.py

.PHONY: check-main-loop
check: check-main-loop
check-main-loop: build/host/test_main_loop
	./build/host/test_main_loop
MAIN_LOOP = src/q2_lang.c src/app.c src/look.c src/worldclock.c src/extra_tools.c src/currency.c $(wildcard src/calendar_view.c)
build/host/test_main_loop: tests/test_main_loop.c src/platform_q2.c $(MAIN_LOOP) src/app.h src/look.h src/browse.h src/calendar_sync.h src/currency_fetch.h src/q2_app_dir.h src/worldclock_data.inc
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Isrc -o $@ tests/test_main_loop.c $(MAIN_LOOP) -lm

# Generate offline IANA data before compiling either host or device.
src/worldclock_data.inc: tools/gen_worldclock.py src/worldclock.c
	python3 $<
build/q2/worldclock.o build/host/check build/host/test_app_logic build/host/test_worldclock: src/worldclock_data.inc

.PHONY: check-ringtone-wave
check: check-ringtone-wave
check-ringtone-wave: build/host/test_ringtone_wave
	./build/host/test_ringtone_wave
build/host/test_ringtone_wave: tests/test_ringtone_wave.c src/browse.c src/weather_proxy.c src/weather_proxy.h src/browse.h src/app.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -DHOST_TEST -Isrc -o $@ tests/test_ringtone_wave.c src/weather_proxy.c src/q2_lang.c

$(WEATHER_ICONS) &: tools/weather_icons.py
	mkdir -p $(CARD)/weather/icons
	python3 tools/weather_icons.py $(CARD)/weather/icons

.PHONY: check-weather-search
check: check-weather-search
check-weather-search: build/host/test_weather_search
	./build/host/test_weather_search

build/host/test_weather_search: tests/test_weather_search.c src/weather_browse.c src/weather.c src/http.c src/art.c src/weather.h src/http.h src/art.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -DHOST -Isrc -o $@ tests/test_weather_search.c src/weather.c src/http.c src/art.c -lcurl -lm -lpthread src/q2_lang.c

build/host/weather-pages: src/weather_browse.c src/weather.c src/http.c src/art.c src/weather.h src/http.h src/art.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -DHOST -o $@ src/weather_browse.c src/weather.c src/http.c src/art.c -lcurl -lm -lpthread src/q2_lang.c
.PHONY: pairing-consent-check
pairing-consent-check:
	python3 tests/test_pairing_consent.py
check: pairing-consent-check

build/host/test_weather: src/weather.c tests/test_weather.c
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -o $@ $^ -lm
build/q2/http.o build/q2/weather_proxy.o build/host/weather-pages build/host/weather-integrated build/host/utilities-menu: src/weather_log.h
build/host/test_http: src/http.c tests/test_http.c src/weather_log.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -DHOST -o $@ $(filter %.c,$^) -lm -lpthread
build/host/test_art: src/art.c tests/test_art.c
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -DHOST -o $@ $^
.PHONY: pairing-limit-check
pairing-limit-check:
	python3 tests/test_pairing_limit.py
check: pairing-limit-check

.PHONY: calendar-with-helper-check
check: calendar-with-helper-check
calendar-with-helper-check: build/host/calendar-player
	python3 tests/test_calendar_with_helper.py build/host/calendar-player
build/host/calendar-player: tests/calendar_player.c src/calendar_http.c src/calendar_cache.c src/calendar_pair.c src/calendar_sync.c src/calendar_view.c src/app.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -o $@ tests/calendar_player.c -lcurl -lpthread

weather-check: build/host/weather-pages build/host/weather-integrated build/host/utilities-menu build/host/test_weather build/host/test_http build/host/test_art
	./build/host/test_weather
	./build/host/test_http
	./build/host/test_art
	python3 -I tests/test_pages.py build/host/weather-pages build/host/utilities-menu build/host/weather-integrated

.PHONY: check-menu-language
check: check-menu-language
check-menu-language: build/host/utilities-menu build/host/weather-integrated
	python3 -B tests/test_menu_language.py $^

.PHONY: check-weather-text
check: check-weather-text
check-weather-text: build/host/test_weather_text
	./build/host/test_weather_text
build/host/test_weather_text: tests/test_weather_text.c src/weather_browse.c src/weather.c src/http.c src/art.c src/weather.h src/http.h src/art.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -DHOST -DWEATHER_INTEGRATED -o $@ tests/test_weather_text.c src/weather.c src/http.c src/art.c -lm -lpthread src/q2_lang.c

.PHONY: weather-check

.PHONY: check-weather-save
check: check-weather-save
check-weather-save: build/host/test_weather_save
	./build/host/test_weather_save
build/host/test_weather_save: tests/test_weather_save.c src/weather_browse.c src/weather.c src/http.c src/art.c src/weather.h src/http.h src/art.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -DHOST -Isrc -o $@ tests/test_weather_save.c src/weather.c src/http.c src/art.c -lcurl -lm -lpthread src/q2_lang.c

build/q2/weather_browse.o build/q2/weather.o build/q2/http.o build/q2/art.o: private WEATHER_CPPFLAGS = -D_GNU_SOURCE -DWEATHER_INTEGRATED

.PHONY: check-calendar-certificates
check: check-calendar-certificates
check-calendar-certificates: build/host/test_calendar_certificates
	./build/host/test_calendar_certificates
build/host/test_calendar_certificates: tests/test_calendar_certificates.c src/calendar_http.c src/calendar_http.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -o $@ tests/test_calendar_certificates.c

build/q2/weather_browse.o build/q2/weather.o build/q2/http.o build/q2/art.o: src/weather.h src/http.h src/art.h
build/q2/weather_browse.o build/host/test_weather_save: src/card_settle.h

.PHONY: check-tls-minimum
check: check-tls-minimum
check-tls-minimum: build/host/test_tls_minimum
	./build/host/test_tls_minimum
build/host/test_tls_minimum: tests/test_tls_minimum.c src/http.c src/http.h src/calendar_http.c src/calendar_http.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -o $@ tests/test_tls_minimum.c src/http.c src/calendar_http.c -lm

build/q2/weather_proxy.o build/q2/browse.o: src/weather_proxy.h

.PHONY: token-database-check
token-database-check:
	python3 tests/test_token_database.py
check: token-database-check

build/host/weather-integrated: src/weather_browse.c src/weather.c src/http.c src/art.c src/weather.h src/http.h src/art.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -DHOST -DWEATHER_INTEGRATED -o $@ src/weather_browse.c src/weather.c src/http.c src/art.c -lcurl -lm -lpthread src/q2_lang.c

.PHONY: check-ringtone-save
check: check-ringtone-save
check-ringtone-save: build/host/test_ringtone_save
	./build/host/test_ringtone_save
build/host/test_ringtone_save: tests/test_ringtone_save.c src/browse.c src/weather_proxy.c src/weather_proxy.h src/browse.h src/app.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -DHOST_TEST -Isrc -o $@ tests/test_ringtone_save.c src/weather_proxy.c src/q2_lang.c

.PHONY: check-ringtone-part
check: check-ringtone-part
check-ringtone-part: build/host/test_ringtone_part
	./build/host/test_ringtone_part
RINGTONE_PART = src/weather_proxy.c src/app.c src/look.c src/worldclock.c src/extra_tools.c src/currency.c src/q2_lang.c
build/host/test_ringtone_part: tests/test_ringtone_part.c src/browse.c $(RINGTONE_PART) src/weather_proxy.h src/browse.h src/app.h src/worldclock_data.inc
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -Isrc -o $@ tests/test_ringtone_part.c $(RINGTONE_PART) -lm

build/host/utilities-menu: src/menu_main.c src/browse.c src/weather_proxy.c src/weather_proxy.h src/browse.h src/app.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -DHOST_TEST -Isrc -o $@ src/menu_main.c src/browse.c src/weather_proxy.c src/q2_lang.c

.PHONY: token-encryption-check
token-encryption-check:
	python3 tests/test_token_encryption.py
check: token-encryption-check

.PHONY: check-currency check-currency-fetch
check: check-currency check-currency-fetch
check-currency: build/host/test_currency
	./build/host/test_currency
build/host/test_currency: tests/test_currency.c src/currency.c src/currency.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -Isrc -o $@ tests/test_currency.c src/currency.c
check-currency-fetch: build/host/test_currency_fetch
	./build/host/test_currency_fetch
build/host/test_currency_fetch: tests/test_currency_fetch.c src/currency_fetch.c src/currency.c src/currency_fetch.h src/currency.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -std=gnu11 -Isrc -o $@ tests/test_currency_fetch.c src/currency.c -lpthread
build/q2/currency_fetch.o: src/currency_fetch.h src/currency.h
build/q2/currency.o build/q2/currency_fetch.o build/q2/calendar_cache.o build/q2/weather_browse.o build/q2/browse.o: src/card_settle.h
build/host/test_currency build/host/test_currency_fetch build/host/test_calendar_cache build/host/test_weather_worker build/host/test_ringtone_save: src/card_settle.h

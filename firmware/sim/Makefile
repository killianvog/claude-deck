# Desktop simulator for the deck UI. Uses the LVGL + ArduinoJson copies PlatformIO
# downloaded into ../.pio/libdeps (run `tools/deck build` once first).
LIBS    := ../.pio/libdeps/deck
LVGL    := $(LIBS)/lvgl
AJSON   := $(LIBS)/ArduinoJson/src
BUILD   := build
LV_SRC  := $(shell find $(LVGL)/src -name '*.c' 2>/dev/null)
LV_OBJ  := $(patsubst $(LVGL)/src/%.c,$(BUILD)/lvgl/%.o,$(LV_SRC))
FONT_SRC := $(wildcard ../src/fonts/*.c)
FONT_OBJ := $(patsubst ../src/fonts/%.c,$(BUILD)/fonts/%.o,$(FONT_SRC))
APP_SRC := sim.cpp ../src/ui.cpp ../src/protocol.cpp ../src/robot.cpp
FLAGS   := -I. -I../src -I$(BUILD) -I$(LVGL) -I$(AJSON) -DLV_CONF_INCLUDE_SIMPLE -DDECK_FW_BUILD=0

$(BUILD)/sim: $(BUILD)/lv_conf.h $(LV_OBJ) $(FONT_OBJ) $(APP_SRC) ../src/*.h
	@$(CXX) -std=c++17 -O1 -Wall -Wno-unused-parameter $(FLAGS) $(APP_SRC) $(LV_OBJ) $(FONT_OBJ) -o $@

# fonts are C (designated initializers), so they build with $(CC) like LVGL
$(BUILD)/fonts/%.o: ../src/fonts/%.c $(BUILD)/lv_conf.h
	@mkdir -p $(dir $@)
	@$(CC) -c -O1 -Wall $(FLAGS) $< -o $@

# same lv_conf as the firmware, but ticks come from the simulator loop
$(BUILD)/lv_conf.h: ../include/lv_conf.h
	@mkdir -p $(BUILD)
	sed 's/^#define LV_TICK_CUSTOM 1/#define LV_TICK_CUSTOM 0/' $< > $@

$(BUILD)/lvgl/%.o: $(LVGL)/src/%.c $(BUILD)/lv_conf.h
	@mkdir -p $(dir $@)
	@$(CC) -c -O1 -w $(FLAGS) $< -o $@

clean:
	rm -rf $(BUILD)
.PHONY: clean

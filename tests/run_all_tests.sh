#!/bin/bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
BOLD='\033[1m'
NC='\033[0m'

echo -e "${BOLD}====================================================${NC}"
echo -e "${BOLD}              HHKB firmware test suite          ${NC}"
echo -e "${BOLD}====================================================${NC}\n"

# 1. C Core Unit Tests
echo -e "${BOLD}[1/3] Running Host-Based C Core Unit Tests...${NC}"
clang -Wall -Wextra \
    -I "${SCRIPT_DIR}/tests" \
    -I "${SCRIPT_DIR}/tests/mocks" \
    -I "${SCRIPT_DIR}/stm32/app" \
    -I "${SCRIPT_DIR}/stm32/keys" \
    -I "${SCRIPT_DIR}/stm32/via" \
    -I "${SCRIPT_DIR}/stm32/platform" -I "${SCRIPT_DIR}/stm32/boards/hhkb" \
    -I "${SCRIPT_DIR}/stm32/usb" \
    "${SCRIPT_DIR}/tests/test_core.c" -o "${SCRIPT_DIR}/tests/test_core"
"${SCRIPT_DIR}/tests/test_core"
rm -f "${SCRIPT_DIR}/tests/test_core"
# Key path: keyboard.c with layers.c and vial_features.c
clang -Wall -Wextra -Werror -I "${SCRIPT_DIR}/tests/mocks" -I "${SCRIPT_DIR}/stm32/app" \
    -I "${SCRIPT_DIR}/stm32/keys" -I "${SCRIPT_DIR}/stm32/via" -I "${SCRIPT_DIR}/stm32/platform" \
    -I "${SCRIPT_DIR}/stm32/usb" -I "${SCRIPT_DIR}/stm32/ec" "${SCRIPT_DIR}/tests/test_keyboard.c" -o "${SCRIPT_DIR}/tests/test_keyboard"
"${SCRIPT_DIR}/tests/test_keyboard"
rm -f "${SCRIPT_DIR}/tests/test_keyboard"
clang -Wall -Wextra -Werror -I "${SCRIPT_DIR}/stm32/app" \
    "${SCRIPT_DIR}/tests/test_fmt.c" "${SCRIPT_DIR}/stm32/app/fmt.c" -o "${SCRIPT_DIR}/tests/test_fmt"
"${SCRIPT_DIR}/tests/test_fmt"
rm -f "${SCRIPT_DIR}/tests/test_fmt"
clang -Wall -Wextra -I "${SCRIPT_DIR}/tests/mocks" \
    "${SCRIPT_DIR}/tests/test_memory_hooks.c" "${SCRIPT_DIR}/stm32/app/memory.c" \
    -o "${SCRIPT_DIR}/tests/test_memory_hooks"
"${SCRIPT_DIR}/tests/test_memory_hooks"
rm -f "${SCRIPT_DIR}/tests/test_memory_hooks"
clang -Wall -Wextra -I "${SCRIPT_DIR}/tests/mocks" -I "${SCRIPT_DIR}/stm32/app" \
    -I "${SCRIPT_DIR}/stm32/platform" -I "${SCRIPT_DIR}/stm32/boards/hhkb" -I "${SCRIPT_DIR}/stm32/usb" -I "${SCRIPT_DIR}/stm32/keys" \
    -I "${SCRIPT_DIR}/stm32/via" "${SCRIPT_DIR}/tests/test_features.c" "${SCRIPT_DIR}/stm32/keys/oneshot.c" \
    "${SCRIPT_DIR}/stm32/keys/macros.c" -o "${SCRIPT_DIR}/tests/test_features"
"${SCRIPT_DIR}/tests/test_features"
rm -f "${SCRIPT_DIR}/tests/test_features"

clang -Wall -Wextra -Wno-unused-variable -DconfigTICK_RATE_HZ=1000 \
    -I "${SCRIPT_DIR}/stm32/platform" -I "${SCRIPT_DIR}/stm32/boards/hhkb" -I "${SCRIPT_DIR}/tests/mocks" -I "${SCRIPT_DIR}/stm32/app" \
    -I "${SCRIPT_DIR}/stm32/keys" -I "${SCRIPT_DIR}/stm32/usb" \
    "${SCRIPT_DIR}/tests/test_via_keycodes.c" "${SCRIPT_DIR}/stm32/via/via.c" \
    -o "${SCRIPT_DIR}/tests/test_via_keycodes"
"${SCRIPT_DIR}/tests/test_via_keycodes"
rm -f "${SCRIPT_DIR}/tests/test_via_keycodes"

# USB report routing (app_usb_tinyusb.c with FreeRTOS/TinyUSB mocks)
clang -std=c11 -Wall -Wextra -Werror -I "${SCRIPT_DIR}/tests/usb_mocks" -I "${SCRIPT_DIR}/stm32/usb" \
    -I "${SCRIPT_DIR}/stm32/app" -I "${SCRIPT_DIR}/stm32/platform" -I "${SCRIPT_DIR}/stm32/boards/hhkb" \
    "${SCRIPT_DIR}/tests/test_usb_routing.c" "${SCRIPT_DIR}/stm32/usb/app_usb_tinyusb.c" \
    -o "${SCRIPT_DIR}/tests/test_usb_routing"
"${SCRIPT_DIR}/tests/test_usb_routing"
rm -f "${SCRIPT_DIR}/tests/test_usb_routing"

# HHKB host-only algorithm and EEPROM guard tests
ECK_TEST_DIR="${SCRIPT_DIR}/tests"
ECK_MOCKS_DIR="${SCRIPT_DIR}/tests/eck_mocks"
STM32_DIR="${SCRIPT_DIR}/stm32"
# Tests #include module .c files: copied alone so their quoted includes find the mocks, not real headers.
MODULE_SRC_DIR="$(mktemp -d)"
trap 'rm -rf "$MODULE_SRC_DIR"' EXIT
cp "${STM32_DIR}/boards/hhkb/dip_modes.c" "${STM32_DIR}/platform/indicators_system.c" \
    "${STM32_DIR}/via/eck_keymap_storage.c" "${STM32_DIR}/hybrid/hybrid_power_logic.c" "$MODULE_SRC_DIR"
clang -std=c11 -Wall -Wextra -Werror -O2 -I "${STM32_DIR}/ec" \
    "${STM32_DIR}/ec/rapid_trigger.c" "${ECK_TEST_DIR}/test_rapid_trigger.c" \
    -o "${ECK_TEST_DIR}/test_rapid_trigger"
"${ECK_TEST_DIR}/test_rapid_trigger"
rm -f "${ECK_TEST_DIR}/test_rapid_trigger"
clang -std=c11 -Wall -Wextra -Werror -I "${STM32_DIR}/via" \
    "${ECK_TEST_DIR}/test_settings_storage_guard.c" -o "${ECK_TEST_DIR}/test_settings_storage_guard"
"${ECK_TEST_DIR}/test_settings_storage_guard"
rm -f "${ECK_TEST_DIR}/test_settings_storage_guard"
clang -std=c11 -Wall -Wextra -Werror -I "${ECK_MOCKS_DIR}" -I "$MODULE_SRC_DIR" -I "${STM32_DIR}/platform" -I "${STM32_DIR}/boards/hhkb" \
    "${ECK_TEST_DIR}/test_dip_modes.c" -o "${ECK_TEST_DIR}/test_dip_modes"
"${ECK_TEST_DIR}/test_dip_modes"
clang -std=c11 -Wall -Wextra -Werror -DVIAL_ENABLE -I "${ECK_MOCKS_DIR}" -I "$MODULE_SRC_DIR" -I "${STM32_DIR}/platform" \
    -I "${STM32_DIR}/boards/hhkb" "${ECK_TEST_DIR}/test_dip_modes.c" -o "${ECK_TEST_DIR}/test_dip_modes"
"${ECK_TEST_DIR}/test_dip_modes" # Vial build: the Fn+Ctrl+V chord
rm -f "${ECK_TEST_DIR}/test_dip_modes"
clang -std=c11 -Wall -Wextra -Werror -DHHKB_JIS -I "${ECK_MOCKS_DIR}" -I "$MODULE_SRC_DIR" -I "${STM32_DIR}/platform" \
    -I "${STM32_DIR}/boards/hhkb" "${ECK_TEST_DIR}/test_dip_modes_jis.c" -o "${ECK_TEST_DIR}/test_dip_modes_jis"
"${ECK_TEST_DIR}/test_dip_modes_jis"
rm -f "${ECK_TEST_DIR}/test_dip_modes_jis"
clang -std=c11 -Wall -Wextra -Werror -I "${STM32_DIR}/platform" -I "${STM32_DIR}/boards/hhkb" -I "${STM32_DIR}/keys" -I "${STM32_DIR}/hybrid" \
    "${ECK_TEST_DIR}/test_hybrid_chords.c" "${STM32_DIR}/hybrid/hybrid_chords.c" -o "${ECK_TEST_DIR}/test_hybrid_chords"
"${ECK_TEST_DIR}/test_hybrid_chords"
clang -std=c11 -Wall -Wextra -Werror -DHHKB_JIS -I "${STM32_DIR}/platform" -I "${STM32_DIR}/boards/hhkb" -I "${STM32_DIR}/keys" \
    -I "${STM32_DIR}/hybrid" "${ECK_TEST_DIR}/test_hybrid_chords.c" "${STM32_DIR}/hybrid/hybrid_chords.c" \
    -o "${ECK_TEST_DIR}/test_hybrid_chords"
"${ECK_TEST_DIR}/test_hybrid_chords" # JIS positions
rm -f "${ECK_TEST_DIR}/test_hybrid_chords"
for test_name in test_keymap_storage test_indicators_system test_hybrid_power; do
    clang -std=c11 -Wall -Wextra -Werror -I "${ECK_MOCKS_DIR}" -I "$MODULE_SRC_DIR" -I "${STM32_DIR}/hybrid" \
        -I "${STM32_DIR}/boards/hhkb" -DFIXTURE_DIR="\"${ECK_TEST_DIR}/fixtures\"" "${ECK_TEST_DIR}/${test_name}.c" -o "${ECK_TEST_DIR}/${test_name}"
    "${ECK_TEST_DIR}/${test_name}"
    rm -f "${ECK_TEST_DIR}/${test_name}"
done

# 2. Python Tool Tests
echo -e "${BOLD}[2/3] Running Python Tool Unit Tests...${NC}"
uv run python3 -m unittest discover -s "${SCRIPT_DIR}/tests" -p "test_*.py"

# 3. Web flasher checks (web/eck.js against the Python tools)
echo -e "${BOLD}[3/3] Running Web Flasher Checks...${NC}"
if command -v node >/dev/null; then
    node "${SCRIPT_DIR}/web/eck.test.mjs"
else
    echo -e "${YELLOW}node not found: skipping web/eck.test.mjs${NC}"
fi

echo -e "\n${GREEN}${BOLD}🎉 All test suites completed successfully!${NC}\n"

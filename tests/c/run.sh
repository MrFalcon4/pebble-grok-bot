#!/bin/sh
# Host-compiles the pure C logic and runs its tests with warnings as errors
# and ASan/UBSan.
set -e
cd "$(dirname "$0")"
FLAGS="-std=c11 -Wall -Wextra -Werror -Wshadow -fsanitize=address,undefined -g"
cc $FLAGS -I../../src/c utf8_test.c ../../src/c/utf8.c -o utf8_test.out
./utf8_test.out
cc $FLAGS -I../../src/c thread_test.c ../../src/c/thread.c ../../src/c/utf8.c -o thread_test.out
./thread_test.out
cc $FLAGS -Ishim -I../../src/c model_test.c ../../src/c/model.c ../../src/c/thread.c ../../src/c/utf8.c -o model_test.out
./model_test.out
cc $FLAGS -I../../src/c bot_icon_test.c ../../src/c/bot_icon.c -o bot_icon_test.out
./bot_icon_test.out

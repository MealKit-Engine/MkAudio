#!/bin/bash
# Do files of format 2 still sound the same as in 0.7.0? Plays one script of format 2 features with the library of 0.7.0 and with this one, without a
# device, and compares a hash of every 100 ms. Not part of ctest: it builds 0.7.0 first (once, in build/regress).
#   tests/regress/regress.sh <sample-coop checkout> [library, default build/linux/libmkaudio.a, from the root of this repository]
# The sounds are those of the co-op sample as they were then (its commit is below), so any clone with that commit works.
set -e
SAMPLE=$(cd "${1:?give a checkout of sample-coop}" && pwd)
cd "$(dirname "$0")/../.."
OLD=9428e37 # MkAudio 0.7.0
SAMPLE_COMMIT=6c5180d
NEW=${2:-build/linux/libmkaudio.a}; OUT=build/regress; CXX=${CXX:-clang++}
mkdir -p $OUT/sounds
[ -d $OUT/sounds/assets ] || git -C "$SAMPLE" archive $SAMPLE_COMMIT assets/sounds assets/sounds.events | tar x -C $OUT/sounds
if [ ! -x $OUT/old ]; then
    mkdir -p $OUT/src && git archive $OLD | tar x -C $OUT/src
    cmake -S $OUT/src -B $OUT/lib -DCMAKE_BUILD_TYPE=Release -DMKAUDIO_BUILD_TESTS=OFF -DMKAUDIO_BUILD_TOOL=OFF && cmake --build $OUT/lib
    $CXX -std=c++20 -O1 -w -I$OUT/src/include tests/regress/Regress.cpp $OUT/lib/libmkaudio.a -o $OUT/old -lpthread -ldl -lm
fi
$CXX -std=c++20 -O1 -w -Iinclude tests/regress/Regress.cpp "$NEW" -o $OUT/new -lpthread -ldl -lm
bad=0
for mode in sfx music; do
    [ -f $OUT/old_$mode.txt ] || $OUT/old $OUT/sounds $mode > $OUT/old_$mode.txt
    $OUT/new $OUT/sounds $mode > $OUT/new_$mode.txt
    if cmp -s $OUT/old_$mode.txt $OUT/new_$mode.txt; then echo "$mode: SAME ($(wc -l < $OUT/new_$mode.txt) lines)"
    else echo "$mode: DIFFERENT, first at:"; diff $OUT/old_$mode.txt $OUT/new_$mode.txt | head -5 || true; bad=1; fi
done
exit $bad

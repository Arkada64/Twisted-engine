# sh net/tests/fuzz.sh [seconds for each, 60]   the attack test (fuzz.cpp); ends with 0 when nothing broke
# For the whole test give it an hour each. 
S=${1:-60}; O=${O:-/tmp/fuzz}; mkdir -p $O; cd "$(dirname "$0")/../.."
F="-std=c++20 -O1 -g -fsanitize=address,undefined,fuzzer-no-link -fno-sanitize-recover=undefined -D_GLIBCXX_ASSERTIONS"
A=$(ls net/*.cpp | grep -v "https_win\|bridge.cpp\|plug.cpp"); for f in $A; do clang++ $F -c $f -o $O/$(basename $f .cpp).o || exit 2; done; R=0
for w in 1 2 3 4; do
  L=$(ls $O/*.o); [ $w = 1 ] && L=$(ls $O/*.o | grep -v upnp.o)
  clang++ -Wno-everything $F -fsanitize=fuzzer -DWHAT=$w net/tests/fuzz.cpp $L -lssl -lcrypto -lpthread -o $O/f$w || exit 2
done
[ "$1" = build ] && exit 0
for w in 1 2 3 4; do mkdir -p $O/c$w; $O/f$w -max_total_time=$S -max_len=4096 -artifact_prefix=$O/broken$w- $O/c$w > $O/log$w 2>&1 && echo "ok   $w: $(grep -o 'Done.*' $O/log$w)" || { echo "FAIL $w"; grep -m8 "BROKEN\|runtime error\|ERROR\|    #[0-9]* .*net/" $O/log$w; R=1; }; done; exit $R

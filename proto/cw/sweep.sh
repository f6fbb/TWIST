#!/bin/bash
# sweep.sh - success rates of cwd's stages against the SNR (cwsim files)
# output: snr stage ok total
cd "$(dirname "$0")"
W=${W:-/tmp/cwsweep}; mkdir -p $W
SEEDS=${SEEDS:-10}
for snr in $(seq ${SNR0:--24} ${STEP:-2} ${SNR1:--6}); do
  declare -A ok=() tot=()
  for seed in $(seq 1 $SEEDS); do
    # 9 loops: 8 cycles of CW after a carrier
    ./cwsim -s $snr -n 9 -S $seed $W/s.wav 2>/dev/null
    for k in a b c; do
      while read -r st t text; do
        [ "$st" = "$k" ] || continue
        tot[$k]=$(( ${tot[$k]:-0} + 1 ))
        case "$k" in
          a|b) [[ "$text" == *"F5ZZO JN03XX"* ]] && ok[$k]=$(( ${ok[$k]:-0} + 1 )) ;;
          c)   [ "$text" = "F5ZZO JN03XX" ] && ok[$k]=$(( ${ok[$k]:-0} + 1 )) ;;
        esac
      done < <(./cwd -k $k $W/s.wav | head -8)
    done
    # d with 2, 4, 8 cycles: files cut after 3, 5, 9 loops
    for nc in 2 4 8; do
      ./cwsim -s $snr -n $((nc + 1)) -S $seed $W/d.wav 2>/dev/null
      r=$(./cwd -k d $W/d.wav | head -1)
      tot[d$nc]=$(( ${tot[d$nc]:-0} + 1 ))
      [ "$r" = "d F5ZZO JN03XX" ] && ok[d$nc]=$(( ${ok[d$nc]:-0} + 1 ))
    done
  done
  for k in a b c d2 d4 d8; do echo "$snr $k ${ok[$k]:-0} ${tot[$k]:-0}"; done
  unset ok tot
done

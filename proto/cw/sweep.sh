#!/bin/bash
# sweep.sh - success rates of cwd's stages against the SNR (cwsim files)
# output lines: snr stage ok total
#   a b c       one segment at a time: hard, soft, its copies added (c: exact)
#   dN          N cycles added by the message's period, exact text
#   gN vN fN    the same with the syntax: exact; accepted (OK) and exact;
#               accepted but wrong (false decodes: must stay 0)
#   wN WN FN    word by word (fixed words over all copies): exact;
#               accepted and exact; accepted but wrong
#   rN RN EN    the result (r line): exact; accepted and exact; accepted but wrong
#   with TEL=1 (a telemetry word changing each cycle), also, over the cycles:
#   tN TN XN    telemetry exact; accepted and exact; accepted but wrong
# WPM (15), SEEDS (10), SNR0..SNR1 by STEP; CWD, CWSIM: the programs
cd "$(dirname "$0")"
W=${W:-/tmp/cwsweep}; mkdir -p $W
CWD=${CWD:-./cwd}; CWSIM=${CWSIM:-./cwsim}
SEEDS=${SEEDS:-10}
MSG="{CALL} {LOC}"; [ -n "$TEL" ] && MSG="{CALL} {LOC} {V}"
for snr in $(seq ${SNR0:--24} ${STEP:-2} ${SNR1:--6}); do
  declare -A ok=() tot=()
  inc() { ok[$1]=$(( ${ok[$1]:-0} + $2 )); tot[$1]=$(( ${tot[$1]:-0} + $3 )); }
  for seed in $(seq 1 $SEEDS); do
    if [ -z "$TEL" ]; then
      $CWSIM -s $snr -w ${WPM:-15} -n 9 -S $seed $W/s.wav 2>/dev/null
      for k in a b c; do
        while read -r st t text; do
          [ "$st" = "$k" ] || continue
          case "$k" in
            a|b) [[ "$text" == *"F5ZZO JN03XX"* ]] && inc $k 1 1 || inc $k 0 1 ;;
            c)   [ "$text" = "F5ZZO JN03XX" ] && inc $k 1 1 || inc $k 0 1 ;;
          esac
        done < <($CWD -k $k $W/s.wav | head -8)
      done
    fi
    for nc in 2 4 8; do
      $CWSIM -s $snr -w ${WPM:-15} -m "$MSG" -n $((nc + 1)) -S $seed -x $W/truth.txt $W/d.wav 2>/dev/null
      out=$($CWD -k d $W/d.wav)
      if [ -z "$TEL" ]; then
        grep -qx "d F5ZZO JN03XX" <<< "$out" && inc d$nc 1 1 || inc d$nc 0 1
        g=$(grep '^g ' <<< "$out")
        [[ "$g" == "g F5ZZO JN03XX "* ]] && inc g$nc 1 1 || inc g$nc 0 1
        if [[ "$g" == *" OK" ]]; then
          if [[ "$g" == "g F5ZZO JN03XX "* ]]; then inc v$nc 1 1; inc f$nc 0 1
          else inc v$nc 0 1; inc f$nc 1 1; echo "# false g: $snr $seed $nc $g" >&2; fi
        else inc v$nc 0 1; inc f$nc 0 1; fi
      fi
      w=$(grep '^w ' <<< "$out")
      [[ "$w" == "w F5ZZO JN03XX "* ]] && inc w$nc 1 1 || inc w$nc 0 1
      if [[ "$w" == *" OK" ]]; then
        if [[ "$w" == "w F5ZZO JN03XX "* ]]; then inc W$nc 1 1; inc F$nc 0 1
        else inc W$nc 0 1; inc F$nc 1 1; echo "# false w: $snr $seed $nc $w" >&2; fi
      else inc W$nc 0 1; inc F$nc 0 1; fi
      r=$(grep '^r ' <<< "$out")
      [[ "$r" == "r F5ZZO JN03XX "* ]] && inc r$nc 1 1 || inc r$nc 0 1
      if [[ "$r" == *" OK" ]]; then
        if [[ "$r" == "r F5ZZO JN03XX OK" ]]; then inc R$nc 1 1; inc E$nc 0 1
        else inc R$nc 0 1; inc E$nc 1 1; echo "# false r: $snr $seed $nc $r" >&2; fi
      else inc R$nc 0 1; inc E$nc 0 1; fi
      if [ -n "$TEL" ]; then
        # the telemetry sent after each carrier (cycle start time ~ carrier end)
        mapfile -t sent < <(awk '$2=="CW"{print $1, $5}' $W/truth.txt)
        ncyc=${#sent[@]}; tot[t$nc]=$(( ${tot[t$nc]:-0} + ncyc )); tot[T$nc]=$(( ${tot[T$nc]:-0} + ncyc )); tot[X$nc]=$(( ${tot[X$nc]:-0} + ncyc ))
        while read -r _ t0 text m verdict; do
          # the cycle sent nearest after t0
          v=$(for e in "${sent[@]}"; do set -- $e; awk -v a="$1" -v b="$t0" 'BEGIN{d=a-b; if (d>-1 && d<20) print 1}' | grep -q 1 && echo "$2"; done | head -1)
          [ -z "$v" ] && continue
          [ "$text" = "$v" ] && ok[t$nc]=$(( ${ok[t$nc]:-0} + 1 ))
          if [ "$verdict" = OK ]; then
            if [ "$text" = "$v" ]; then ok[T$nc]=$(( ${ok[T$nc]:-0} + 1 ))
            else ok[X$nc]=$(( ${ok[X$nc]:-0} + 1 )); echo "# false t: $snr $seed $nc $t0 $text (sent $v)" >&2; fi
          fi
        done < <(grep '^t ' <<< "$out")
      fi
    done
  done
  for k in $(printf '%s\n' "${!tot[@]}" | sort); do echo "$snr $k ${ok[$k]:-0} ${tot[$k]}"; done
  unset ok tot
done

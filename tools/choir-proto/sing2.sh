#!/bin/zsh
S=$1; V="$HOME/Library/Application Support/Loopwright/Voice"; M="$HOME/Music/Loopwright/My Voices"
cd "$V"
while IFS='|' read -r name guide voice shift; do
  [ -f "$S/vc3/$name.wav" ] && continue
  echo "== $name"
  ./.venv-soulx/bin/python convert_voice.py "$S/vc6/$guide.wav" "$M/$voice.wav" "$S/vc3/$name.wav" --tune 0 --tune-amount 0.5 --shift $shift 2>&1 | tail -2
done <<LIST
Full|guide 9|Full|0
Low Nasal|guide 10|Low Nasal|-12
Normal 2|guide 11|Normal|0
Nasal 2|guide 12|Nasal|0
Tunnel 2|guide 13|Tunnel|0
Falsetto 2|guide 14|Falsetto|0
Head 2|guide 15|Head|0
High Chipmunk 2|guide 16|High Chipmunk|12
Low 2|guide 17|Low|-12
Low Tunnel 2|guide 18|Low Tunnel|-12
Kid 2|child 19|Kid|0
Kid same notes 2|guide 20|Kid|0
Low Nasal 2|guide 21|Low Nasal|-12
LIST
echo done

#!/usr/bin/env bash
# Compare a fresh bot's rotation roots against an old bot of the same class/spec.
# usage: compare-rotation-roots.sh <newGuid> <oldGuid>
set -u
NEW=${1:?new guid}; OLD=${2:?old guid}
export MYSQL_PWD=${MYSQL_PWD:-'Tst9pKq2!Wm7xR4z'}
ROOTS="500915,500995,503092,560518,800954,806887,804137,804138,560558,802450,801761,802792,501062,500453,501034,520711"
q() { mysql -u acore_test -h 127.0.0.1 acore_test_characters -N -e "$1"; }
echo "== spellbook size"
q "SELECT c.guid, c.name, c.class, c.level, (SELECT COUNT(*) FROM character_spell s WHERE s.guid=c.guid) spells FROM characters c WHERE c.guid IN ($NEW,$OLD) ORDER BY c.guid;"
echo "== rotation roots (new then old)"
for g in $NEW $OLD; do
  echo -n "$g: "; q "SELECT GROUP_CONCAT(spell ORDER BY spell) FROM character_spell WHERE guid=$g AND spell IN ($ROOTS);"
done
echo "== roots the old bot has and the new one does not (must be empty)"
q "SELECT GROUP_CONCAT(o.spell ORDER BY o.spell) FROM character_spell o WHERE o.guid=$OLD AND o.spell IN ($ROOTS) AND NOT EXISTS (SELECT 1 FROM character_spell n WHERE n.guid=$NEW AND n.spell=o.spell);"
echo "== roots the new bot has and the old one does not (must be empty)"
q "SELECT GROUP_CONCAT(n.spell ORDER BY n.spell) FROM character_spell n WHERE n.guid=$NEW AND n.spell IN ($ROOTS) AND NOT EXISTS (SELECT 1 FROM character_spell o WHERE o.guid=$OLD AND o.spell=n.spell);"
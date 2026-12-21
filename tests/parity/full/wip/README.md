Work in progress for the route bot (tools/route_bot.py, pc/parity/bot.cpp): plans, level notes and checkpoint routes
for levels that don't reach their end yet, kept here so they outlive a scratch folder. Not used by any test.

- plans_1-3/: missions 1-3 plans (3_1, 3_2; `i` the invincible fallback; fm*/t*/p* floor maps and trials).
- plans_4-6/: missions 4-6 plans (5_3, 6_2). `6_2c.txt` goes on from `checkpoints/ck6_2b.txt --from 7486` (it reaches
  the radio room, about 50.8,-10.8); `5_3c.txt` from `checkpoints/ck5_3a.txt --from 5947` (plants the first radar
  charge and climbs down the ladder). The checkpoints were made with `--level M_S_carry`, the level's reference
  (dolphin-parity/ref/route_M_S.txt) as --schedule and no cut: go on from them with the same level and
  `--schedule-until 999999`, or they don't replay.
- analysis/: what each level's scripts need (objectives, the messages that complete them, starts), from level data.
- checkpoints/: bot routes to go on from (`route_bot.py make --go-on FILE --from UPDATE`).

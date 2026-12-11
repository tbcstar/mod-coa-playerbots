---
area: tooling
type: changed
audience: operators
title: Load-test preflight validates this fork's bot cost switches
---

The imported valley51 load-observation scripts gated every phase on a local Ollama
"HumanLike" model, which this fork does not ship. `linux_load_preflight.py` now
validates the CoA Bot cost switches instead: `CoaBots.Scheduling.Enable`,
`CoaBots.Scheduling.Adaptive`, `CoaBots.Budgets.Enable`,
`CoaBots.Spells.OptimizeRankLookup` and `CoaBots.Spells.LazyCleanseScan`, with the
same phase names (A1/A2/A3/L3/L4) so reported results stay comparable. The Ollama
endpoint and model checks and the `--ollama-url` option are gone; the runner keeps
its call signature but does not require a model. The worldserver log format the
runner parses is unchanged, so the phase reports stay the same shape.

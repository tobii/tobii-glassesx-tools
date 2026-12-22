# optional-jsonl

`optional` fields unset, set to their default, and set to something else. Pins SPEC 5.1:
an optional field is written exactly when it is set, so one set to 0 or "" is written
and one never set is not (an empty cell in CSV, an absent key in JSON Lines).

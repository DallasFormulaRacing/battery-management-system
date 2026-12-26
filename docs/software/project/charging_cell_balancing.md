# Cell balancing

The rules and limits are in `App/services/program/balancing.h`. Sessions run
inside the measurement loop (`cb_run()`), once a second.

| | Charging session | Standalone session |
| --- | --- | --- |
| Started by | the charging state machine, when highest minus lowest cell is above **Balance above** | `CM5_BalanceControl` Start (0x783) |
| Settings from | `CM5_ChargeControl` (0x782): TargetDelta, BalanceAboveDelta. 10 / 30 mV until sent | the Start itself: TargetDelta, MinCellVoltage, Duration |
| Drains | cells more than the target above the lowest | the same |
| Cells left alone | below 3.60 V, unless the spread is 100 mV or more | below MinCellVoltage, always |
| Time limit | 30 min | Duration, at most 4 h |

- Deltas are whole mV, 1 to 100. MinCellVoltage is 3.000 to 4.200 V. Values out
  of range are refused, never clamped: a Start ends at once with StopReason
  InvalidSetting, and a bad pair in ChargeControl leaves the last valid one in
  use without touching charging.
- A running charging session takes a new target at its next update.
- The charger is off while a charging session runs. If a session gives up (time
  limit, hot IC, charger fault, ...), the charger charges for 5 minutes before
  the next one.
- A BMS fault turns balancing off. A charger fault ends a charging session but
  does not fault the BMS.
- `BMS_CellBalancingStatus` (0x141) shows the session and why it ended.

The SOC estimate takes the balance current (PWM duty x cell voltage / 20 ohm)
out of the groups that are balancing (`balance_current()` in `bms.c`).

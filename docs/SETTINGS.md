# Settings

All settings are configured in the OpenRAC launcher's **Mods** tab and read once when the game starts. Out-of-range values are clamped to safe limits, and starting counts are capped by their maximums (for example, `start_rockets` cannot exceed `max_rockets`).

## Economy & Availability

| Setting | Key | Default | Range | Description |
|---|---|---:|---|---|
| **Price** | `price` | `180000` | `0`–`100000000` | Bolts Giant Clank costs at a Gadgetron vendor (25% off with the Persuader). |
| **Sell at vendors** | `vendor_row` | `true` | on / off | Adds Giant Clank (and his ammo/charge rows once owned) to Gadgetron vendors and the PDA. |
| **Infinite ammo** | `infinite_ammo` | `false` | on / off | Rockets, cannon balls, and transformation charges never run out. |
| **PDA price markup** | `pda_markup` | `2` | `1`–`10` | Price multiplier applied by the PDA to vendor ammo and charge prices. |

## Transformation & Charges

| Setting | Key | Default | Range | Description |
|---|---|---:|---|---|
| **Transform hold time** | `hold_seconds` | `0.5` | `0.5`–`10.0` (step `0.5`) | Seconds to hold **R3** to shrink back into Ratchet. |
| **Giant Clank time limit** | `giant_seconds` | `45` | `0`–`600` | Seconds Giant Clank lasts before shrinking back automatically (last 5 seconds tick down). `0` = no limit. |
| **Charge price** | `charge_price` | `125` | `1`–`6000` | Bolts per transformation charge at a vendor. |
| **Max charges** | `max_charges` | `5` | `1`–`9` | Maximum transformation charges you can hold. |
| **Charges per transformation** | `charge_cost` | `1` | `1`–`9` | Charges spent each time you transform (clamped to `max_charges`). |
| **Charges with the ability** | `start_charges` | `1` | `0`–`9` | Charges granted when you buy Giant Clank (never lowers what you already hold). |

## Rockets, Cannon & Ammo Crates

| Setting | Key | Default | Range | Description |
|---|---|---:|---|---|
| **GC Rocket price** | `rocket_price` | `12` | `1`–`6000` | Bolts per rocket at a vendor. |
| **GC Blast price** | `cannon_price` | `320` | `1`–`6000` | Bolts per cannon ball at a vendor. |
| **Max rockets** | `max_rockets` | `200` | `50`–`999` | Maximum rockets you can hold. |
| **Max cannon balls** | `max_cannon` | `8` | `1`–`999` | Maximum cannon balls you can hold. |
| **Rockets with the ability** | `start_rockets` | `100` | `0`–`999` | Rockets granted when you buy Giant Clank (never lowers what you hold). |
| **Cannon balls with the ability** | `start_cannon` | `4` | `0`–`999` | Cannon balls granted when you buy Giant Clank (never lowers what you hold). |
| **Ammo crate drops** | `crate_every` | `4` | `0`–`50` | Enables Giant Clank ammo drops from ammo crates using the game's native shortfall-first rule (`0` = never drop; any value `> 0` enables native parity). |
| **Rockets per crate pickup** | `crate_rockets` | `2` | `1`–`50` | Rockets gained per crate rocket pickup (native crates spawn 1 pickup 80% of the time, or 2 pickups 20% of the time). |
| **Cannon balls per crate pickup** | `crate_cannon` | `1` | `1`–`50` | Cannon balls gained per crate cannon pickup (1 pickup 80% of the time, 2 pickups 20% of the time). |

## Combat & Balance

| Setting | Key | Default | Range | Description |
|---|---|---:|---|---|
| **Circle rocket damage** | `rocket_damage` | `3.0` | `0.5`–`1000.0` (step `0.5`) | Damage of each Circle rocket (direct hit or blast). |
| **Circle rocket blast radius** | `rocket_radius` | `3.0` | `0.5`–`15.0` (step `0.5`) | Blast radius of each Circle rocket. |
| **Rockets per Circle volley** | `rockets_per_volley` | `2` | `1`–`2` | Arm pods fired per Circle volley (1 ammo per rocket). |
| **Circle aim assist cone** | `aim_cone_degrees` | `20` | `5`–`120` | Half-angle in degrees in front of Giant Clank for rocket auto-aim (`20` matches the original game). |
| **Square punch damage** | `punch_damage` | `40.0` | `0.5`–`1000.0` (step `0.5`) | Damage per hit of the Square punch combo. |
| **Cross landing damage** | `landing_damage` | `40.0` | `0.5`–`1000.0` (step `0.5`) | Damage of the Cross jump landing shockwave and descent stomp. |
| **Triangle blast damage** | `blast_damage` | `20.0` | `0.5`–`1000.0` (step `0.5`) | Damage per tick while the Triangle blast sphere touches an enemy. |
| **Triangle blast size** | `blast_size_percent` | `100` | `25`–`300` | Size of the Triangle blast sphere as a percentage of the original. |
| **Triangle cooldown** | `blast_cooldown_percent` | `100` | `0`–`500` | Cooldown between Triangle blasts as a percentage of the original (~5 seconds). `0` = none. |
| **Damage taken** | `damage_taken_percent` | `100` | `0`–`1000` | Multiplier on damage Giant Clank takes. `0` = invincible. |

## Performance & Visuals

| Setting | Key | Default | Range | Description |
|---|---|---:|---|---|
| **Exact transformation scenes** | `baked_scenes` | `3` | `0`–`3` | `0` = jointed pieces only; `1` = exact pose every tick (~70 MB cache, ~0.5 GB RAM); `2` = every second tick; `3` = automatic (jointed on Android, exact on desktop). |

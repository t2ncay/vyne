---
id: vchem
title: vchem
group: Domain Libraries
icon: fa-flask
order: 20
description: Periodic-table data and physical constants.
---

# vchem

`vchem` provides chemistry data. The facade imports the landed `vchem_common` sub-module:

```vyne
use external "vchem/vchem.vy";
```

| Sub-module | Surface |
| :--- | :--- |
| `vchem_common` | Physical constants and periodic-table accessors for elements 1–54 (H through Xe). |

Import a sub-module directly to keep the compile unit small:

```vyne
use external "vchem/vchem_common/vchem_common.vy";
```

## Constants

`vchem.Constants` holds SI values from the 2019 redefinition / CODATA 2018:

| Constant | Meaning |
| :--- | :--- |
| `AVOGADRO` | Avogadro constant, mol⁻¹ |
| `BOLTZMANN` | Boltzmann constant, J/K |
| `R_GAS` | Universal gas constant, J/(mol·K) |
| `STD_PRESSURE` | Standard pressure, Pa |
| `STD_TEMPERATURE` | 273.15 K |
| `WATER_BOILING_K` | 373.15 K |
| `BODY_TEMPERATURE_K` | 310.15 K |
| `KT_BODY` | kT at body temperature, J |
| `KCAL_TO_KJ` | 4.184 |
| `KCAL_PER_MOL_TO_KT_300` | 1.6782 |
| `ANGSTROM_TO_NM` / `ANGSTROM_TO_M` | 0.1 / 1e-10 |
| `DEG_TO_RAD` / `RAD_TO_DEG` | conversion factors |
| `TWO_PI`, `PHI` | 2π and the golden ratio |

```vyne
energy := 5.0 * vchem.Constants.KCAL_TO_KJ;
out(vchem.Constants.R_GAS);
```

## Elements

Elements 1–54 are tabulated. Accessors are bounds-checked; out-of-range atomic numbers return a sentinel (`0.0`, `"X"`, or `"unknown"`).

| Function | Result |
| :--- | :--- |
| `vchem.atomic_mass(z)` | Standard atomic weight |
| `vchem.covalent_radius(z)` | Single-bond covalent radius, Å |
| `vchem.vdw_radius(z)` | van der Waals radius, Å |
| `vchem.electronegativity(z)` | Pauling electronegativity |
| `vchem.symbol(z)` | Element symbol |
| `vchem.name(z)` | Element name |
| `vchem.atomic_number(symbol)` | Atomic number, or `0` if unknown |
| `vchem.MAX_Z` | Highest supported atomic number (54) |

```vyne
z := vchem.atomic_number("C");        # 6
out(vchem.atomic_mass(z));            # 12.011
out(vchem.symbol(26));                # Fe
```

## Using graphs with chemistry

General-purpose graphs belong to the independent [vgraph](page:vgraph) module.
Import it explicitly alongside chemistry data:

```vyne
use external "vchem/vchem.vy";
use external "vgraph/vgraph.vy";

from :: Array<Int64> := [0, 1];
to :: Array<Int64> := [1, 2];
g :: vgraph.Types.Graph := vgraph.build_unweighted(3, from, to, false);
out(vchem.atomic_mass(6));
out(vgraph.component_count(g));
```

The former `vchem/vgraph/vgraph.vy` import and `vchem` graph API have moved to
`vgraph/vgraph.vy` and the `vgraph` namespace. See the [migration guide](page:vgraph).

## Status

`vchem_common` is the stable surface. `vmol` and `vsmiles` are planned but not yet written; the facade deliberately does not re-export half-finished modules.

## See also

- [Library Overview](page:libs)
- [vgraph](page:vgraph)
- [vsparse](page:vsparse)
- [vbio](page:vbio)

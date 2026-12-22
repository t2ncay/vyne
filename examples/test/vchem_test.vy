# Chemistry-only import: the facade does not require vgraph.
use external "vchem/vchem.vy";

ruleset { dynamic_casting };

if vchem.atomic_number("C") != 6 || vchem.atomic_mass(6) != 12.011 {
    out("FAIL: carbon lookup");
    exit(1);
}
if vchem.symbol(26) != "Fe" || vchem.name(6) != "Carbon" {
    out("FAIL: element names");
    exit(1);
}
if vchem.MAX_Z != 54 || vchem.atomic_mass(55) != 0.0 || vchem.symbol(-1) != "X" {
    out("FAIL: table bounds");
    exit(1);
}
out("vchem tests passed");

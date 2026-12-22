# vchem/vchem.vy — top-level facade for the vchem namespace.
#
# Physical constants and periodic-table accessors live in vchem_common.
# vmol and vsmiles can be added as they stabilize.
# General-purpose graphs are an independent module; consumers needing
# them should also `use external "vgraph/vgraph.vy";`.

use "vchem_common/vchem_common.vy";

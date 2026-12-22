# vgraph/vgraph.vy — standalone facade for general-purpose graphs.
# `use external "vgraph/vgraph.vy";` imports graph construction and all
# algorithms in the vgraph namespace, without a chemistry dependency.

use "Types.vy";
use "BFS.vy";
use "DFS.vy";
use "Dijkstra.vy";

ruleset { dynamic_casting };

module vgraph;

deploy vgraph;

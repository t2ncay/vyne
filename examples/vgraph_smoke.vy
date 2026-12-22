use external "vgraph/vgraph.vy";

ruleset { dynamic_casting };

# A weighted directed graph, independent of chemistry.
from :: Array<Int64> := [0, 0, 1, 2];
to :: Array<Int64> := [1, 2, 2, 3];
weights :: Array<Float64> := [1.0, 5.0, 2.0, 1.0];
g :: vgraph.Types.Graph := vgraph.build_graph(4, from, to, weights, true);

out("nodes      = " + string(g.n));
out("degree(0)  = " + string(vgraph.degree(g, 0)));
hops :: Array<Int64> := vgraph.bfs_distances(g, 0);
out("hops to 3  = " + string(hops[3]));
out("distance   = " + string(vgraph.shortest_distance(g, 0, 3)));
out("path nodes = " + string(vgraph.shortest_path(g, 0, 3).size()));

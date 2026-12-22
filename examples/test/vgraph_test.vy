use external "vgraph/vgraph.vy";

ruleset { dynamic_casting };

fn check(ok :: Bool, label :: String) -> Int64 {
    if !ok {
        out("FAIL: " + label);
        return 1;
    }
    return 0;
}

failures :: Int64 := 0;

# Directed weighted graph with an isolated node. Hop distance and
# weighted distance intentionally choose different routes to node 2.
from :: Array<Int64> := [0, 0, 1, 2];
to :: Array<Int64> := [1, 2, 2, 3];
w :: Array<Float64> := [1.0, 5.0, 2.0, 1.0];
g :: vgraph.Types.Graph := vgraph.build_graph(5, from, to, w, true);
failures = failures + check(g.n == 5 && g.m == 4, "directed graph counts");
failures = failures + check(g.offset.size() == 6 && g.offset[5] == 4, "CSR sentinel");
failures = failures + check(vgraph.degree(g, 0) == 2 && vgraph.degree(g, 4) == 0, "degrees");

hops :: Array<Int64> := vgraph.bfs_distances(g, 0);
failures = failures + check(hops[0] == 0 && hops[2] == 1 && hops[3] == 2 && hops[4] == -1, "BFS distances");
bfs :: Array<Int64> := vgraph.bfs_order(g, 0);
failures = failures + check(bfs.size() == 4 && bfs[0] == 0 && bfs[1] == 1 && bfs[2] == 2 && bfs[3] == 3, "BFS order");
dfs :: Array<Int64> := vgraph.dfs_order(g, 0);
failures = failures + check(dfs.size() == 4 && dfs[0] == 0 && dfs[1] == 1 && dfs[2] == 2 && dfs[3] == 3, "DFS order");

dist :: Array<Float64> := vgraph.dijkstra(g, 0);
failures = failures + check(dist[0] == 0.0 && dist[2] == 3.0 && dist[3] == 4.0 && dist[4] == vgraph.INF, "weighted distances and INF");
pred :: Array<Int64> := vgraph.dijkstra_with_pred(g, 0);
failures = failures + check(pred[0] == -1 && pred[2] == 1 && pred[3] == 2 && pred[4] == -1, "predecessors");
path :: Array<Int64> := vgraph.reconstruct_path(pred, 0, 3);
failures = failures + check(path.size() == 4 && path[0] == 0 && path[1] == 1 && path[2] == 2 && path[3] == 3, "path reconstruction");
failures = failures + check(vgraph.shortest_distance(g, 0, 3) == 4.0, "shortest distance wrapper");
failures = failures + check(vgraph.shortest_path(g, 0, 3).size() == 4, "shortest path wrapper");
failures = failures + check(vgraph.shortest_path(g, 0, 4).size() == 0, "unreachable path");
failures = failures + check(vgraph.shortest_path(g, 0, 0).size() == 1, "source path");

topo :: Array<Int64> := vgraph.topological_sort(g);
positions :: Array<Int64> := [0, 0, 0, 0, 0];
through i :: 0..topo.size()-1 -> loop { positions[topo[i]] = i; };
failures = failures + check(topo.size() == 5, "topological sort includes isolated node");
through e :: 0..from.size()-1 -> loop {
    failures = failures + check(positions[from[e]] < positions[to[e]], "topological edge ordering");
};

# Undirected graph has two connected components and stores both directions.
ufrom :: Array<Int64> := [0, 1, 3];
uto :: Array<Int64> := [1, 2, 4];
ug :: vgraph.Types.Graph := vgraph.build_unweighted(5, ufrom, uto, false);
failures = failures + check(ug.m == 6 && vgraph.degree(ug, 1) == 2, "undirected construction");
comp :: Array<Int64> := vgraph.connected_components(ug);
failures = failures + check(comp[0] == comp[2] && comp[3] == comp[4] && comp[0] != comp[3], "component labels");
failures = failures + check(vgraph.component_count(ug) == 2, "component count");
failures = failures + check(vgraph.shortest_distance(ug, 2, 0) == 2.0, "unweighted reverse path");
failures = failures + check(vgraph.topological_sort(ug).size() == 0, "cycle detection");

# Direct construction exercises the public grouped interface constructor.
direct_adj :: Array<Int64> := [1];
direct_weight :: Array<Float64> := [2.5];
direct_offset :: Array<Int64> := [0, 1, 1];
direct :: vgraph.Types.Graph := vgraph.Types.Graph(2, 1, direct_adj, direct_weight, direct_offset);
failures = failures + check(vgraph.shortest_distance(direct, 0, 1) == 2.5, "direct graph constructor");

# Backtrack from one branch and reuse the stack slots for the next.
branch_from :: Array<Int64> := [0, 0, 1, 2];
branch_to :: Array<Int64> := [1, 2, 3, 4];
branch :: vgraph.Types.Graph := vgraph.build_unweighted(5, branch_from, branch_to, true);
branch_order :: Array<Int64> := vgraph.dfs_order(branch, 0);
failures = failures + check(branch_order.size() == 5 && branch_order[0] == 0 && branch_order[1] == 1 && branch_order[2] == 3 && branch_order[3] == 2 && branch_order[4] == 4, "DFS branch backtracking");

empty_edges :: Array<Int64> := [];
empty_weights :: Array<Float64> := [];
empty :: vgraph.Types.Graph := vgraph.build_graph(0, empty_edges, empty_edges, empty_weights, true);
failures = failures + check(empty.n == 0 && empty.m == 0 && empty.offset.size() == 1 && empty.offset[0] == 0, "empty CSR");
failures = failures + check(vgraph.component_count(empty) == 0 && vgraph.topological_sort(empty).size() == 0, "empty graph algorithms");
default_weight :: vgraph.Types.Graph := vgraph.build_graph(5, branch_from, branch_to, empty_weights, true);
failures = failures + check(vgraph.shortest_distance(default_weight, 0, 4) == 2.0, "default edge weights");

if failures > 0 { exit(1); }
out("vgraph tests passed");

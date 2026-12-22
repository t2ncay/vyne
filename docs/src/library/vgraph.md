---
id: vgraph
title: vgraph
group: Data & Plotting
icon: fa-project-diagram
order: 21
description: General-purpose CSR graphs, BFS, DFS, connected components, topological sort, and Dijkstra.
---

# vgraph

`vgraph` is an independent, general-purpose graph module. Import the facade to
load construction and all algorithms; it has no dependency on `vchem`:

```vyne
use external "vgraph/vgraph.vy";
```

## Construction

`vgraph.Types.Graph` stores a compressed sparse row (CSR) adjacency list:

| Field | Type | Meaning |
| :--- | :--- | :--- |
| `n` | `Int64` | Node count; nodes are numbered `0` through `n - 1`. |
| `m` | `Int64` | Stored directed-edge count. |
| `adj` | `Array<Int64>` | Flattened neighbour list of length `m`. |
| `weight` | `Array<Float64>` | Parallel edge weights of length `m`. |
| `offset` | `Array<Int64>` | Length `n + 1`; node `i` uses edges in `[offset[i], offset[i + 1])`. |

```vyne
use external "vgraph/vgraph.vy";
ruleset { dynamic_casting };

from :: Array<Int64> := [0, 0, 1, 2];
to :: Array<Int64> := [1, 2, 2, 3];
weights :: Array<Float64> := [1.0, 5.0, 2.0, 1.0];

g :: vgraph.Types.Graph := vgraph.build_graph(4, from, to, weights, true);
dist := vgraph.dijkstra(g, 0);
out(dist[3]); # 4.0: 0 -> 1 -> 2 -> 3
path := vgraph.shortest_path(g, 0, 3);
out(path.size()); # 4
```

- `build_graph(n, from, to, weights, directed)` builds CSR in O(V + E).
- `directed = false` stores both directions for each input edge.
- `build_unweighted(n, from, to, directed)` gives every edge weight `1.0`.
- Missing entries in `weights` default to `1.0`.
- `degree(g, i)` returns the out-degree of node `i`.
- Existing CSR data can be wrapped with
  `vgraph.Types.Graph(n, m, adj, weight, offset)`.

Pass equal-length `from` and `to` arrays with valid node indices. Traversal
sources and destinations must also be valid indices. Direct CSR construction
requires consistent array lengths and offsets.

## Algorithms

All functions below are in the `vgraph` namespace.

| Function | Result |
| :--- | :--- |
| `bfs_distances(g, src)` | Hop counts, `-1` for unreachable nodes. |
| `bfs_order(g, src)` | BFS visit order starting at `src`. |
| `dfs_order(g, src)` | Iterative DFS preorder starting at `src`. |
| `connected_components(g)` | Component id per node; use on undirected graphs. |
| `component_count(g)` | Number of connected components; use on undirected graphs. |
| `topological_sort(g)` | Directed acyclic graph ordering; empty array if cyclic. |
| `dijkstra(g, src)` | Weighted distances, `vgraph.INF` for unreachable nodes. |
| `dijkstra_with_pred(g, src)` | Predecessor vector, `-1` for the source and unreachable nodes. |
| `reconstruct_path(pred, src, dst)` | Node sequence from source to destination; empty if unreachable. |
| `shortest_distance(g, src, dst)` | Single-pair weighted distance. |
| `shortest_path(g, src, dst)` | Single-pair weighted path. |

BFS and DFS run in O(V + E). Dijkstra uses the dense O(V² + E)
implementation and requires non-negative weights. `vgraph.INF` is `1.0e300`.
For many distance queries from one source, call `dijkstra` once and index its
result. BFS counts hops regardless of edge weights.

## Migration from vchem

| Previous API | Current API |
| :--- | :--- |
| `use external "vchem/vgraph/vgraph.vy";` | `use external "vgraph/vgraph.vy";` |
| Graphs implicitly loaded by `vchem/vchem.vy` | Import `vgraph/vgraph.vy` explicitly. |
| `vchem.Types.Graph` or `vchem.Graph` | `vgraph.Types.Graph` |
| `vchem.build_graph`, `vchem.build_unweighted` | `vgraph.build_graph`, `vgraph.build_unweighted` |
| `vchem` graph algorithm functions and `INF` | Same names under `vgraph`. |

Chemistry constants and element accessors stay in `vchem`. Applications needing
both import both facades, as shown in `examples/vchem_smoke.vy`.

## Examples and verification

From the repository root:

```sh
vynec --run examples/vgraph_smoke.vy
vynec --run examples/test/vgraph_test.vy
vynec --run examples/vchem_smoke.vy
python scripts/run_tests.py --suite graph --compiler ./vynec.exe
```

The regression test imports only `vgraph` and checks CSR construction, directed
and undirected edges, BFS/DFS, isolated nodes, connected components, topological
ordering and cycle detection, weighted distances, predecessors, unreachable
paths, convenience functions, and direct interface construction.
The registered `graph` suite also checks chemistry-only imports and the combined
chemistry/graph smoke example. On Linux, use `--compiler ./vynec`.

## See also

- [Library Overview](page:libs)
- [vchem](page:vchem)
- [vsparse](page:vsparse)

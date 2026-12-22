# vgraph/DFS.vy — depth-first search, connected components, and
# topological sort.
#
# Iterative DFS throughout. The recursive form is easier to read but
# hits C's stack limit on deep graphs, and the interpreter has no tail-call
# elimination.

ruleset { dynamic_casting };

module vgraph;

# DFS visit order. `order[k]` is the k-th node visited. Each node
# appears exactly once, but the ordering depends on adjacency order —
# for a graph with cycles, there is no canonical DFS order.
fn :: vgraph dfs_order(g :: vgraph.Types.Graph, src :: Int64) -> Array<Int64> {
    order :: Array<Int64> := [];
    seen :: Array<Int64> := [];
    through _i :: 0..g.n-1 -> loop { seen.push(0); };

    # Stack of (node, next-edge-index) pairs, encoded as two parallel
    # arrays. Pushing node alone loses the resume position, which
    # makes the traversal recursive in disguise.
    stack_node :: Array<Int64> := [];
    stack_edge :: Array<Int64> := [];
    through _i :: 0..g.n-1 -> loop {
        stack_node.push(0);
        stack_edge.push(0);
    };

    stack_node[0] = src;
    stack_edge[0] = g.offset[src];
    depth :: Int64 := 1;
    seen[src] = 1;
    order.push(src);

    while depth > 0 {
        top :: Int64 := depth - 1;
        u :: Int64 := stack_node[top];
        ei :: Int64 := stack_edge[top];

        if ei < g.offset[u + 1] {
            stack_edge[top] = ei + 1;
            v :: Int64 := g.adj[ei];
            if seen[v] == 0 {
                seen[v] = 1;
                order.push(v);
                stack_node[depth] = v;
                stack_edge[depth] = g.offset[v];
                depth = depth + 1;
            }
        } else {
            # Logical pop keeps the typed stack arrays native.
            depth = depth - 1;
        }
    }

    return order;
}

# Label each node with a component id. Component ids are 0-based and
# assigned in node order. Isolated nodes each get their own component.
fn :: vgraph connected_components(g :: vgraph.Types.Graph) -> Array<Int64> {
    comp :: Array<Int64> := [];
    through _i :: 0..g.n-1 -> loop { comp.push(-1); };

    next_id :: Int64 := 0;
    stack_node :: Array<Int64> := [];
    stack_edge :: Array<Int64> := [];
    through _i :: 0..g.n-1 -> loop {
        stack_node.push(0);
        stack_edge.push(0);
    };

    through s :: 0..g.n-1 -> loop {
        if comp[s] >= 0 { continue; }

        stack_node[0] = s;
        stack_edge[0] = g.offset[s];
        depth :: Int64 := 1;
        comp[s] = next_id;

        while depth > 0 {
            top :: Int64 := depth - 1;
            u :: Int64 := stack_node[top];
            ei :: Int64 := stack_edge[top];

            if ei < g.offset[u + 1] {
                stack_edge[top] = ei + 1;
                v :: Int64 := g.adj[ei];
                if comp[v] < 0 {
                    comp[v] = next_id;
                    stack_node[depth] = v;
                    stack_edge[depth] = g.offset[v];
                    depth = depth + 1;
                }
            } else {
                depth = depth - 1;
            }
        }

        next_id = next_id + 1;
    };

    return comp;
}

# Number of connected components.
fn :: vgraph component_count(g :: vgraph.Types.Graph) -> Int64 {
    comp :: Array<Int64> := vgraph.connected_components(g);
    max_id :: Int64 := -1;
    through i :: 0..comp.size()-1 -> loop {
        if comp[i] > max_id { max_id = comp[i]; }
    };
    return max_id + 1;
}

# Topological sort via Kahn's algorithm. Returns an ordering where
# every edge u -> v has u appearing before v. Empty array if the
# graph contains a cycle. Undirected graphs are always cyclic (every
# edge is a 2-cycle), so this is only meaningful for directed input.
fn :: vgraph topological_sort(g :: vgraph.Types.Graph) -> Array<Int64> {
    indeg :: Array<Int64> := [];
    through _i :: 0..g.n-1 -> loop { indeg.push(0); };

    through u :: 0..g.n-1 -> loop {
        lo :: Int64 := g.offset[u];
        hi :: Int64 := g.offset[u + 1];
        through e :: lo..hi-1 -> loop {
            v :: Int64 := g.adj[e];
            indeg[v] = indeg[v] + 1;
        };
    };

    order :: Array<Int64> := [];
    queue :: Array<Int64> := [];
    through i :: 0..g.n-1 -> loop {
        if indeg[i] == 0 { queue.push(i); }
    };

    head :: Int64 := 0;
    while head < queue.size() {
        u :: Int64 := queue[head];
        head = head + 1;
        order.push(u);

        lo :: Int64 := g.offset[u];
        hi :: Int64 := g.offset[u + 1];
        through e :: lo..hi-1 -> loop {
            v :: Int64 := g.adj[e];
            indeg[v] = indeg[v] - 1;
            if indeg[v] == 0 { queue.push(v); }
        };
    }

    # Any node not emitted is part of a cycle.
    if order.size() != g.n {
        return [];
    }
    return order;
}

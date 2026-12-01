# coding=utf-8
# PyOccam hypergraph generation
# Adapted from the original OCCAM web interface ocGraph.py (Python 2)
# Ported to Python 3 for PyOccam by David Percy / Claude
#
# Requires: igraph (pip install igraph)

import re

try:
    import igraph
except ImportError:
    igraph = None


def generate(model_name, varlist, hide_iv=True, hide_dv=False, dv_name="",
             full_var_names=False, all_higher_order=False):
    """
    Generate an igraph Graph representing the hypergraph structure of an OCCAM model.

    Args:
        model_name:       Model string e.g. "IV:AZ:BZ" or "IV:ABZ:CZ"
        varlist:          List of (full_name, abbrev) pairs from manager.get_variable_names_and_abbrevs()
        hide_iv:          If True, omit IV/IVI variables not in any component (default True)
        hide_dv:          If True, omit the DV node from the graph (default False)
        dv_name:          Abbreviation of the DV variable — used for directed filtering
        full_var_names:   If True, label nodes with full names instead of abbreviations
        all_higher_order: If True, always use hyperedge nodes (even for dyadic relations)

    Returns:
        igraph.Graph object, or empty Graph if model has no components
    """
    if igraph is None:
        raise ImportError("Hypergraph support requires igraph: pip install igraph")

    # Parse model name into components; strip IV and IVI tokens
    components = model_name.split(':')
    components = [s for s in components if s not in ('IVI', 'IV')]

    # For directed systems, keep only components that contain the DV
    if dv_name:
        # Split each component on uppercase boundaries to find variable abbreviations
        def component_vars(comp):
            return re.findall('[A-Z][^A-Z]*', comp)
        components = [c for c in components if dv_name in component_vars(c)]

    # Parse each component into its variable abbreviations
    model = [re.findall('[A-Z][^A-Z]*', c) for c in components]

    if not model:
        return igraph.Graph()

    # Build index: abbrev → full_name
    var_dict = {abbrev: full for full, abbrev in varlist}
    var_names = list(var_dict.keys())

    # If hiding IV nodes, restrict to only variables that appear in model components
    if hide_iv:
        var_names = list({v for rel in model for v in rel})

    # Assign node indices: one per variable, then one per hyperedge (3+ vars or all_higher_order)
    nodes = {}
    for i, v in enumerate(var_names):
        nodes[v] = i

    num_var_nodes = len(var_names)
    num_edge_nodes = 0
    for rel in model:
        if all_higher_order or len(rel) > 2:
            key = "**".join(rel)
            if key not in nodes:
                nodes[key] = num_var_nodes + num_edge_nodes
                num_edge_nodes += 1

    num_vertices = num_var_nodes + num_edge_nodes

    # Build the igraph graph
    graph = igraph.Graph()
    graph.add_vertices(num_vertices)

    for val, node_idx in nodes.items():
        graph.vs[node_idx]["id"] = val
        short = val.replace("**", "")
        graph.vs[node_idx]["abbrev"] = short
        is_hyperedge = "**" in val
        graph.vs[node_idx]["name"] = short if is_hyperedge else var_dict.get(val, val)
        graph.vs[node_idx]["type"] = is_hyperedge  # True = hyperedge node, False = variable node

    # Add edges
    for rel in model:
        if len(rel) == 2 and not all_higher_order:
            # Simple dyadic: direct edge between the two variable nodes
            if rel[0] in nodes and rel[1] in nodes:
                graph.add_edges([(nodes[rel[0]], nodes[rel[1]])])
        else:
            # Higher-order: connect each variable to the central hyperedge node
            key = "**".join(rel)
            if key in nodes:
                comp_node = nodes[key]
                for v in rel:
                    if v in nodes:
                        graph.add_edges([(comp_node, nodes[v])])

    # Optionally remove the DV node
    if dv_name and hide_dv and dv_name in nodes:
        graph.delete_vertices(nodes[dv_name])

    # Set labels
    graph.vs["label"] = [
        v["name"] if full_var_names else v["abbrev"]
        for v in graph.vs
    ]

    return graph


def plot_graph(graph, layout="fr", width=640, height=480, font_size=14, node_size=40):
    """
    Render a hypergraph as an SVG string.

    Args:
        graph:      igraph.Graph from generate()
        layout:     Layout algorithm: "fr" (Fruchterman-Reingold), "kk" (Kamada-Kawai),
                    "rt" (Reingold-Tilford), "sugiyama"
        width:      Image width in pixels
        height:     Image height in pixels
        font_size:  Label font size
        node_size:  Base node size

    Returns:
        SVG string, or None if rendering fails
    """
    if igraph is None:
        raise ImportError("Hypergraph support requires igraph: pip install igraph")

    import io
    try:
        layout_obj = graph.layout(layout)
    except Exception as e:
        raise RuntimeError(f"Hypergraph layout '{layout}' failed: {e}")

    types = graph.vs["type"]
    labels = graph.vs["label"]

    visual_style = {
        "vertex_size": [12 if t else node_size for t in types],
        "vertex_color": ["lightblue" if t else "white" for t in types],
        "vertex_label_size": [0 if t else font_size for t in types],
        "vertex_label": labels,
        "vertex_label_dist": 1.5,
        "bbox": (width, height),
        "margin": node_size,
    }

    buf = io.BytesIO()
    igraph.plot(graph, target=buf, format="svg", layout=layout_obj, **visual_style)
    buf.seek(0)
    return buf.read().decode("utf-8")


def to_gephi(graph):
    """
    Return (nodes_csv_str, edges_csv_str) in Gephi format.
    """
    nodes_lines = ["ID,Label,Type,Size"]
    for v in graph.vs:
        ty = "HyperEdge" if v["type"] else "Variable"
        size = 4 if v["type"] else 10
        nodes_lines.append(f"{v['abbrev']},{v['name']},{ty},{size}")

    edges_lines = ["Source,Target"]
    for n1, n2 in graph.get_edgelist():
        edges_lines.append(f"{graph.vs[n1]['abbrev']},{graph.vs[n2]['abbrev']}")

    return "\n".join(nodes_lines), "\n".join(edges_lines)

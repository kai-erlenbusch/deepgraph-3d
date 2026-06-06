LOAD 'build/release/extension/cosmograph/cosmograph.duckdb_extension';

-- 1. Generate 25 Million random nodes!
-- We use generate_series to instantly create massive amounts of synthetic data
CREATE TABLE mega_nodes AS 
SELECT 
    i::UINTEGER AS id, 
    (random() * 10000)::FLOAT AS x, 
    (random() * 10000)::FLOAT AS y, 
    (random() * 3 + 1)::FLOAT AS size, 
    (random() * 10)::INTEGER AS color, 
    'Synthetic Node ' || i::VARCHAR AS label 
FROM generate_series(1, 25000000) AS s(i);

-- 2. Create the index for guaranteed O(1) latency when clicking
CREATE UNIQUE INDEX idx_mega_id ON mega_nodes(id);

-- 3. Launch the graph explorer
-- Physics simulation is off to prevent 25 million nodes from calculating forces against each other
SELECT * FROM serve_graph(
    'mega_nodes', 
    '{"hoveredPointScale": 3, "simulationEnabled": false, "backgroundColor": "#000000", "spaceSize": 8192}'
);

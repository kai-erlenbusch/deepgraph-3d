LOAD 'build/release/extension/cosmograph/cosmograph.duckdb_extension';

-- 1. Create the nodes table from the 2.8 million row dataset
-- We use dense_rank() to map the string 'model' to an integer color category!
CREATE TABLE lmsys_nodes AS 
SELECT 
    (row_number() OVER())::UINTEGER AS id, 
    x_umap::FLOAT AS x, 
    y_umap::FLOAT AS y, 
    num_of_tokens::FLOAT AS size, 
    (dense_rank() OVER (ORDER BY model))::INTEGER AS color, 
    content AS label 
FROM 'C:\Users\erlen\lmsys.parquet';

-- 2. Create the index for guaranteed O(1) latency when clicking
CREATE UNIQUE INDEX idx_lmsys_id ON lmsys_nodes(id);

-- 3. Launch the graph explorer
-- We disable the simulation (since it is already embedded via UMAP) and increase spaceSize
SELECT * FROM serve_graph(
    'lmsys_nodes', 
    '{"hoveredPointScale": 3, "simulationEnabled": false, "backgroundColor": "#111111", "spaceSize": 8192}'
);

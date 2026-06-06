CREATE TABLE points AS
SELECT 
    ((random() - 0.5) * 100)::FLOAT AS x,
    ((random() - 0.5) * 100)::FLOAT AS y,
    ((random() - 0.5) * 100)::FLOAT AS z,
    (random() * 255)::UTINYINT AS r,
    (random() * 255)::UTINYINT AS g,
    (random() * 255)::UTINYINT AS b,
    255::UTINYINT AS a
FROM range(500000);

LOAD 'D:/exploratory/duckdb-extension/deepgraph-3d/backend/build/release/extension/deepgraph/deepgraph.duckdb_extension';

SELECT * FROM bake_octree('points', 'd:/exploratory/duckdb-extension/deepgraph-3d/frontend/public/data', 10000::UINTEGER);

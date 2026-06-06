#define DUCKDB_EXTENSION_MAIN

#include "deepgraph_extension.hpp"
#include "duckdb.hpp"
#include "duckdb/common/exception.hpp"
#include "duckdb/function/table_function.hpp"
#include "duckdb/parser/parsed_data/create_table_function_info.hpp"
#include "duckdb/execution/expression_executor_state.hpp"
#include "duckdb/main/client_context.hpp"
#include "duckdb/main/connection.hpp"

#include <iostream>
#include <unordered_map>
#include <memory>
#include <cstring>
#include <string>
#include <vector>
#include <fstream>
#include <algorithm>

#ifdef _WIN32
#include <direct.h>
#define MKDIR(path) _mkdir(path)
#define RMDIR(path) system(("rmdir /s /q \"" + std::string(path) + "\"").c_str())
#else
#include <sys/stat.h>
#include <cstdlib>
#define MKDIR(path) mkdir(path, 0777)
#define RMDIR(path) system(("rm -rf \"" + std::string(path) + "\"").c_str())
#endif

namespace duckdb {

// ---------------------------------------------------------
// FastColorMap: Converts categorical strings to floats
// ---------------------------------------------------------
class FastColorMap {
    std::vector<std::unique_ptr<std::string>> arena;
    struct KeyHash {
        std::size_t operator()(const string_t& k) const {
            std::size_t hash = 5381;
            const char* str = k.GetData();
            for (uint32_t i = 0; i < k.GetSize(); ++i) {
                hash = ((hash << 5) + hash) + str[i];
            }
            return hash;
        }
    };
    struct KeyEqual {
        bool operator()(const string_t& lhs, const string_t& rhs) const {
            if (lhs.GetSize() != rhs.GetSize()) return false;
            return memcmp(lhs.GetData(), rhs.GetData(), lhs.GetSize()) == 0;
        }
    };
    std::unordered_map<string_t, float, KeyHash, KeyEqual> map;
    float next_val = 0.0f;
public:
    float get_or_insert(const string_t& c_t) {
        auto it = map.find(c_t);
        if (it != map.end()) {
            return it->second;
        }
        auto new_str = std::unique_ptr<std::string>(new std::string(c_t.GetData(), c_t.GetSize()));
        string_t safe_key(new_str->data(), new_str->size());
        arena.push_back(std::move(new_str));
        float val = next_val++;
        map[safe_key] = val;
        return val;
    }
};

static std::string WrapQuery(const std::string& query) {
    std::string q = query;
    size_t first = q.find_first_not_of(" \t\n\r");
    if (first != std::string::npos) {
        q.erase(0, first);
    } else {
        q.clear();
    }
    
    if (q.length() >= 4) {
        std::string prefix = q.substr(0, 6);
        for (char &c : prefix) c = std::toupper(c);
        if (prefix == "SELECT" || prefix.substr(0, 5) == "WITH ") {
            return "(" + query + ") AS __t";
        }
    }
    return "(SELECT * FROM " + query + ") AS __t";
}

#pragma pack(push, 1)
struct Point {
    float x, y, z;
    float color;
};
#pragma pack(pop)

class OctreeNode;

class OctreeManager {
public:
    std::string base_dir;
    uint32_t max_points_per_node;
    size_t total_buffered_points = 0;
    size_t max_buffered_points = 10000000; // 10M points * 20 bytes = 200 MB

    std::vector<OctreeNode*> active_nodes; 
    std::vector<std::string> index_manifest;

    OctreeManager(std::string dir, uint32_t max_pts) : base_dir(dir), max_points_per_node(max_pts) {
        MKDIR(base_dir.c_str());
    }
    
    void register_node(OctreeNode* node);
    void flush_all();
};

class OctreeNode {
public:
    std::string path;
    double min_x, min_y, min_z;
    double max_x, max_y, max_z;
    
    std::vector<Point> buffer;
    std::unique_ptr<OctreeNode> children[8];
    bool is_split = false;
    uint32_t total_points = 0; 
    OctreeManager* manager;

    OctreeNode(std::string p, double mx, double my, double mz, double M_x, double M_y, double M_z, OctreeManager* mgr) 
        : path(p), min_x(mx), min_y(my), min_z(mz), max_x(M_x), max_y(M_y), max_z(M_z), manager(mgr) {}

    int get_octant(const Point& pt) {
        double mid_x = (min_x + max_x) / 2.0;
        double mid_y = (min_y + max_y) / 2.0;
        double mid_z = (min_z + max_z) / 2.0;
        int octant = 0;
        if (pt.x >= mid_x) octant |= 1;
        if (pt.y >= mid_y) octant |= 2;
        if (pt.z >= mid_z) octant |= 4;
        return octant;
    }

    void insert(const Point& pt) {
        if (is_split) {
            if (buffer.size() < manager->max_points_per_node && (rand() % 100 < 20)) {
                if (buffer.empty()) {
                    manager->register_node(this);
                }
                buffer.push_back(pt);
                manager->total_buffered_points++;
                if (manager->total_buffered_points >= manager->max_buffered_points) {
                    manager->flush_all();
                }
            } else {
                int octant = get_octant(pt);
                children[octant]->insert(pt);
            }
            return;
        }

        if (buffer.empty()) {
            manager->register_node(this);
            if (total_points == 0) {
                manager->index_manifest.push_back(path);
            }
        }

        buffer.push_back(pt);
        manager->total_buffered_points++;
        total_points++;

        if (manager->total_buffered_points >= manager->max_buffered_points) {
            manager->flush_all();
        }

        if (total_points >= manager->max_points_per_node) {
            split();
        }
    }

    void split() {
        is_split = true;
        double mid_x = (min_x + max_x) / 2.0;
        double mid_y = (min_y + max_y) / 2.0;
        double mid_z = (min_z + max_z) / 2.0;
        
        int zoom = 0, tx = 0, ty = 0, tz = 0;
        sscanf(path.c_str(), "%d/%d/%d/%d", &zoom, &tx, &ty, &tz);
        
        for (int i=0; i<8; i++) {
            double c_min_x = (i & 1) ? mid_x : min_x;
            double c_max_x = (i & 1) ? max_x : mid_x;
            double c_min_y = (i & 2) ? mid_y : min_y;
            double c_max_y = (i & 2) ? max_y : mid_y;
            double c_min_z = (i & 4) ? mid_z : min_z;
            double c_max_z = (i & 4) ? max_z : mid_z;
            
            std::string child_path = std::to_string(zoom + 1) + "/" + 
                                     std::to_string(tx * 2 + ((i & 1) ? 1 : 0)) + "/" + 
                                     std::to_string(ty * 2 + ((i & 2) ? 1 : 0)) + "/" + 
                                     std::to_string(tz * 2 + ((i & 4) ? 1 : 0));
                                     
            children[i] = duckdb::make_uniq<OctreeNode>(child_path, c_min_x, c_min_y, c_min_z, c_max_x, c_max_y, c_max_z, manager);
        }

        std::vector<Point> to_push;
        std::vector<Point> kept;
        for (const auto& pt : buffer) {
            if (kept.size() < manager->max_points_per_node && (rand() % 100 < 20)) {
                kept.push_back(pt);
            } else {
                to_push.push_back(pt);
            }
        }
        buffer = std::move(kept);

        for (const auto& pt : to_push) {
            manager->total_buffered_points--;
            int octant = get_octant(pt);
            children[octant]->insert(pt);
        }
    }

    void flush() {
        if (buffer.empty()) return;
        
        std::string full_path = manager->base_dir + "/" + path + ".bin";
        
        // Ensure parent directories exist
        std::string parent_dir = manager->base_dir;
        int zoom = 0, tx = 0, ty = 0, tz = 0;
        sscanf(path.c_str(), "%d/%d/%d/%d", &zoom, &tx, &ty, &tz);
        
        parent_dir += "/" + std::to_string(zoom);
        MKDIR(parent_dir.c_str());
        parent_dir += "/" + std::to_string(tx);
        MKDIR(parent_dir.c_str());
        parent_dir += "/" + std::to_string(ty);
        MKDIR(parent_dir.c_str());
        
        std::ofstream out(full_path, std::ios::binary | std::ios::app);
        out.write(reinterpret_cast<const char*>(buffer.data()), buffer.size() * sizeof(Point));
        out.close();
        
        buffer.clear();
        buffer.shrink_to_fit();
    }
};

void OctreeManager::register_node(OctreeNode* node) {
    active_nodes.push_back(node);
}

void OctreeManager::flush_all() {
    for (auto node : active_nodes) {
        node->flush();
    }
    active_nodes.clear();
    total_buffered_points = 0;
}

// ---------------------------------------------------------
// Table Function: bake_octree
// ---------------------------------------------------------
struct BakeOctreeBindData : public TableFunctionData {
    std::string query;
    std::string output_dir;
    uint32_t max_points_per_node;
};

static unique_ptr<FunctionData> BakeOctreeBind(ClientContext &context, TableFunctionBindInput &input,
                                              vector<LogicalType> &return_types, vector<string> &names) {
    auto result = make_uniq<BakeOctreeBindData>();
    
    result->query = input.inputs[0].ToString();
    result->output_dir = input.inputs[1].ToString();
    
    if (input.inputs.size() == 3) {
        result->max_points_per_node = input.inputs[2].GetValue<uint32_t>();
    } else {
        result->max_points_per_node = 50000;
    }

    return_types.push_back(LogicalType::VARCHAR);
    names.emplace_back("status");
    return std::move(result);
}

struct BakeOctreeState : public GlobalTableFunctionState {
    bool finished = false;
};

static unique_ptr<GlobalTableFunctionState> BakeOctreeInitGlobal(ClientContext &context, TableFunctionInitInput &input) {
    return make_uniq<BakeOctreeState>();
}

static void BakeOctreeFun(ClientContext &context, TableFunctionInput &data, DataChunk &output) {
    auto &state = data.global_state->Cast<BakeOctreeState>();
    if (state.finished) {
        output.SetCardinality(0);
        return;
    }

    auto &bind_data = data.bind_data->Cast<BakeOctreeBindData>();
    
    auto con_ptr = std::make_shared<std::unique_ptr<Connection>>(duckdb::make_uniq<Connection>(*context.db));
    auto& con = **con_ptr;
    std::string safe_query = WrapQuery(bind_data.query);

    auto check_res = con.Query("SELECT * FROM " + safe_query + " LIMIT 0;");
    if (check_res->HasError()) {
        output.SetCardinality(1);
        output.SetValue(0, 0, Value("Error in query: " + check_res->GetErrorObject().Message()));
        state.finished = true;
        return;
    }

    bool has_x = false, has_y = false, has_z = false, has_color = false, has_id = false;
    for (auto& name : check_res->names) {
        if (name == "x") has_x = true;
        if (name == "y") has_y = true;
        if (name == "z") has_z = true;
        if (name == "color") has_color = true;
        if (name == "id") has_id = true;
    }

    std::string minmax_sql = "SELECT MIN(x), MAX(x), MIN(y), MAX(y)";
    if (has_z) minmax_sql += ", MIN(z), MAX(z)";
    minmax_sql += " FROM " + safe_query;

    auto bounds_res = con.Query(minmax_sql);
    if (bounds_res->HasError()) {
        output.SetCardinality(1);
        output.SetValue(0, 0, Value("Error calculating bounds: " + bounds_res->GetErrorObject().Message()));
        state.finished = true;
        return;
    }

    double min_x = 0, max_x = 0, min_y = 0, max_y = 0, min_z = 0, max_z = 0;
    if (bounds_res->RowCount() > 0) {
        min_x = bounds_res->GetValue(0, 0).IsNull() ? 0.0 : bounds_res->GetValue(0, 0).GetValue<double>();
        max_x = bounds_res->GetValue(1, 0).IsNull() ? 0.0 : bounds_res->GetValue(1, 0).GetValue<double>();
        min_y = bounds_res->GetValue(2, 0).IsNull() ? 0.0 : bounds_res->GetValue(2, 0).GetValue<double>();
        max_y = bounds_res->GetValue(3, 0).IsNull() ? 0.0 : bounds_res->GetValue(3, 0).GetValue<double>();
        if (has_z) {
            min_z = bounds_res->GetValue(4, 0).IsNull() ? 0.0 : bounds_res->GetValue(4, 0).GetValue<double>();
            max_z = bounds_res->GetValue(5, 0).IsNull() ? 0.0 : bounds_res->GetValue(5, 0).GetValue<double>();
        }
    }
    
    double dx = max_x - min_x;
    double dy = max_y - min_y;
    double dz = max_z - min_z;
    double max_dim = std::max({dx, dy, dz});
    max_dim *= 1.01;
    
    double cx = min_x + dx/2;
    double cy = min_y + dy/2;
    double cz = min_z + dz/2;

    min_x = cx - max_dim/2;
    max_x = cx + max_dim/2;
    min_y = cy - max_dim/2;
    max_y = cy + max_dim/2;
    min_z = cz - max_dim/2;
    max_z = cz + max_dim/2;

    // Clear output directory
    RMDIR(bind_data.output_dir.c_str());
    
    OctreeManager manager(bind_data.output_dir, bind_data.max_points_per_node);
    auto root = duckdb::make_uniq<OctreeNode>("0/0/0/0", min_x, min_y, min_z, max_x, max_y, max_z, &manager);

    std::string sql = "SELECT ";
    sql += has_x ? "CAST(x AS REAL) AS x, " : "0.0::REAL AS x, ";
    sql += has_y ? "CAST(y AS REAL) AS y, " : "0.0::REAL AS y, ";
    sql += has_z ? "CAST(z AS REAL) AS z, " : "0.0::REAL AS z, ";
    sql += has_color ? "COALESCE(CAST(color AS VARCHAR), '') AS color, " : "''::VARCHAR AS color, ";
    sql += has_id ? "CAST(id AS UINTEGER) AS id " : "0::UINTEGER AS id ";
    sql += "FROM " + safe_query + " WHERE 1=1";
    if (has_x) sql += " AND x IS NOT NULL";
    if (has_y) sql += " AND y IS NOT NULL";
    if (has_z) sql += " AND z IS NOT NULL";

    auto result = con.SendQuery(sql + ";");
    if (result->HasError()) {
        output.SetCardinality(1);
        output.SetValue(0, 0, Value(result->GetErrorObject().Message()));
        state.finished = true;
        return;
    }

    FastColorMap color_map;
    uint64_t total_processed = 0;

    while (true) {
        auto chunk = result->Fetch();
        if (!chunk || chunk->size() == 0) {
            break;
        }
        
        chunk->Flatten();
        idx_t count = chunk->size();
        
        auto x_data = FlatVector::GetData<float>(chunk->data[0]);
        auto y_data = FlatVector::GetData<float>(chunk->data[1]);
        auto z_data = FlatVector::GetData<float>(chunk->data[2]);
        auto color_data = FlatVector::GetData<string_t>(chunk->data[3]);
        auto& color_validity = FlatVector::Validity(chunk->data[3]);
        auto id_data = FlatVector::GetData<uint32_t>(chunk->data[4]);

        for (idx_t i = 0; i < count; i++) {
            Point pt;
            pt.x = x_data[i];
            pt.y = y_data[i];
            pt.z = z_data[i];
            
            if (color_validity.RowIsValid(i)) {
                pt.color = color_map.get_or_insert(color_data[i]);
            } else {
                pt.color = color_map.get_or_insert(string_t(""));
            }

            root->insert(pt);
            total_processed++;
        }
    }

    manager.flush_all();

    // Write index.json
    std::string index_path = manager.base_dir + "/index.json";
    std::ofstream idx_out(index_path);
    idx_out << "{\n";
    idx_out << "  \"global_bounds\": {\n";
    idx_out << "    \"min_x\": " << min_x << ",\n";
    idx_out << "    \"max_x\": " << max_x << ",\n";
    idx_out << "    \"min_y\": " << min_y << ",\n";
    idx_out << "    \"max_y\": " << max_y << ",\n";
    idx_out << "    \"min_z\": " << min_z << ",\n";
    idx_out << "    \"max_z\": " << max_z << "\n";
    idx_out << "  },\n";
    idx_out << "  \"tiles\": [\n";
    for (size_t i = 0; i < manager.index_manifest.size(); i++) {
        idx_out << "    \"" << manager.index_manifest[i] << "\"";
        if (i < manager.index_manifest.size() - 1) idx_out << ",";
        idx_out << "\n";
    }
    idx_out << "  ]\n";
    idx_out << "}\n";
    idx_out.close();

    std::string status = "Successfully baked " + std::to_string(total_processed) + " points into Octree.";
    
    output.SetCardinality(1);
    output.SetValue(0, 0, Value(status));
    
    state.finished = true;
}

static void LoadInternal(ExtensionLoader &loader) {
    TableFunctionSet bake_octree_set("bake_octree");
    bake_octree_set.AddFunction(TableFunction("bake_octree", 
        {LogicalType::VARCHAR, LogicalType::VARCHAR}, 
        BakeOctreeFun, BakeOctreeBind, BakeOctreeInitGlobal));
    bake_octree_set.AddFunction(TableFunction("bake_octree", 
        {LogicalType::VARCHAR, LogicalType::VARCHAR, LogicalType::UINTEGER}, 
        BakeOctreeFun, BakeOctreeBind, BakeOctreeInitGlobal));
    loader.RegisterFunction(bake_octree_set);
}

void DeepgraphExtension::Load(ExtensionLoader &loader) {
    LoadInternal(loader);
}

std::string DeepgraphExtension::Name() {
    return "deepgraph";
}

std::string DeepgraphExtension::Version() const {
#ifdef EXT_VERSION_DEEPGRAPH
    return EXT_VERSION_DEEPGRAPH;
#else
    return "";
#endif
}

} // namespace duckdb

extern "C" {
DUCKDB_CPP_EXTENSION_ENTRY(deepgraph, loader) {
    duckdb::LoadInternal(loader);
}
}

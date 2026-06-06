# Deepgraph 3D 🌌

Deepgraph 3D is a high-performance, true Out-of-Core, WebGPU-accelerated point cloud and scatterplot rendering engine designed for massive datasets. Built as the architectural successor to Nomic Deepscatter, Deepgraph 3D combines a highly optimized DuckDB C++ backend with a cutting-edge Three.js Shading Language (TSL) frontend to seamlessly stream and render hundreds of millions of 3D data points directly in the browser at 60 FPS.

## 🚀 Features

### Backend (DuckDB C++ Extension)
- **Out-of-Core Baking Engine**: Processes multi-billion point datasets seamlessly by flushing fixed-memory chunks directly to binary tile streams (`.bin`).
- **Recursive Spatial Partitioning**: Computes exact Level 0 bounding boxes and builds a multi-level Octree (for 3D data) or Quadtree (for 2D data).
- **Intelligent Subsampling (LOD)**: Retains ~20% of points at the parent level while recursively pushing 80% to children, establishing continuous, artifact-free Level of Detail.
- **Tree Map Generation (`index.json`)**: Pre-computes exact bounding volumes and tile indices for the frontend, eliminating the HTTP 404 storms associated with sparse 3D point data.
- **Blistering Performance**: Leverages pure C++11 and DuckDB's internal `FlatVector` columnar engine for minimal overhead mapping.

### Frontend (WebGPU + TSL)
- **Seamless Octree Streaming**: An intelligent `TileManager` autonomously streams spatial chunks while culling parent nodes once children are loaded—completely preventing Z-fighting and overdraw.
- **Hardware-level Anti-Aliasing**: Utilizes GPU hardware derivatives (`fwidth`) to guarantee perfect 1-pixel soft edges regardless of zoom level, entirely eliminating pixelation and blockiness.
- **1x1 Pixel WebGPU Picking**: Replaces heavy full-screen render targets with an ultra-efficient 1x1 picking texture powered by `camera.setViewOffset()` for zero-lag mouse hover detection.
- **Deepscatter Rendering Architecture**:
  - **Microscopic Point Sizing**: Dynamically locks point sizes to exact physical screen pixels (e.g., 1.4px to 4.0px based on zoom).
  - **Stochastic Sub-pixel Dithering**: Employs TSL `hash()` and probabilistic `Discard` to simulate sub-8-bit opacities, allowing you to perfectly resolve delicate topological "cracks" and voids.
- **Instant 2D/2.5D Mode Switching**: Smoothly flattens millions of points to a 2D plane on the GPU instantaneously without shader recompilation.

## 🛠️ Technology Stack

- **Backend:** C++11, DuckDB Extension API, CMake
- **Frontend:** Vite + TypeScript
- **Rendering:** Three.js (`three/webgpu` + `three/tsl`)
- **Data Format:** Interleaved 16-byte Binary Buffers `[X(4), Y(4), Z(4), RGBA(4)]`

## 💻 Local Development

### Prerequisites
- Node.js (v18+)
- CMake & MSVC (Windows) or GCC/Clang (Linux/Mac)
- A modern browser with **WebGPU enabled** (Chrome 113+, Edge 113+, Firefox Nightly, or Safari 18+).

### 1. Backend Build & Data Generation
1. Compile the DuckDB extension:
   ```cmd
   cd backend
   configure_and_build.bat
   ```
2. Generate your massive spatial tree using the custom DuckDB table function:
   ```cmd
   build\release\Release\duckdb.exe -unsigned -c ".read test_bake.sql"
   ```
   *This will generate a hierarchical tree of binary tiles and an `index.json` directly into `../frontend/public/data/`.*

### 2. Frontend Development
1. Install dependencies:
   ```cmd
   cd ../frontend
   npm install
   ```
2. Start the Vite server:
   ```cmd
   npm run dev
   ```
   The application will be available at `http://localhost:5173`.

## 📄 License
MIT License

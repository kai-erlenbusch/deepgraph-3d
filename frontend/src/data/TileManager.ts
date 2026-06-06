import * as THREE from 'three';

export interface BoundingBox {
  minX: number;
  minY: number;
  minZ: number;
  maxX: number;
  maxY: number;
  maxZ: number;
}

export interface TileData {
  key: string;
  interleavedBuffer: ArrayBuffer;
  numRows: number;
}

export class TileNode {
  zoom: number;
  x: number;
  y: number;
  z: number;
  bounds: BoundingBox;
  box3: THREE.Box3;
  tileData: TileData | null = null;
  lastAccessFrame: number = 0;
  children: TileNode[] | null = null;

  constructor(zoom: number, x: number, y: number, z: number, bounds: BoundingBox) {
    this.zoom = zoom;
    this.x = x;
    this.y = y;
    this.z = z;
    this.bounds = bounds;
    this.box3 = new THREE.Box3(
      new THREE.Vector3(bounds.minX, bounds.minY, bounds.minZ),
      new THREE.Vector3(bounds.maxX, bounds.maxY, bounds.maxZ)
    );
  }

  intersects(frustum: THREE.Frustum): boolean {
    return frustum.intersectsBox(this.box3);
  }
}

export class TileManager {
  private baseUrl: string;
  public root: TileNode | null = null;
  public activeTiles: TileData[] = [];
  
  private validTiles: Set<string> = new Set();
  
  private fetchCache: Map<string, Promise<TileData | null>> = new Map();
  private currentFrame = 0;
  public maxCacheSize = 200;

  constructor(baseUrl: string) {
    this.baseUrl = baseUrl;
  }

  public async init() {
    try {
      const res = await fetch(`${this.baseUrl}/index.json`);
      if (!res.ok) throw new Error("Could not fetch index.json");
      const index = await res.json();
      
      index.tiles.forEach((t: string) => this.validTiles.add(t));
      
      const gb = index.global_bounds;
      const rootBounds: BoundingBox = {
        minX: gb.min_x, minY: gb.min_y, minZ: gb.min_z,
        maxX: gb.max_x, maxY: gb.max_y, maxZ: gb.max_z
      };
      
      this.root = new TileNode(0, 0, 0, 0, rootBounds);
      await this.loadTile(this.root);
    } catch (e) {
      console.error("TileManager init error:", e);
    }
  }

  private getTileUrl(zoom: number, x: number, y: number, z: number): string {
    return `${this.baseUrl}/${zoom}/${x}/${y}/${z}.bin`;
  }

  public async loadTile(node: TileNode): Promise<TileData | null> {
    const key = `${node.zoom}/${node.x}/${node.y}/${node.z}`;
    if (this.fetchCache.has(key)) {
      return this.fetchCache.get(key)!;
    }

    const promise = fetch(this.getTileUrl(node.zoom, node.x, node.y, node.z))
      .then(async res => {
        if (!res.ok) return null;
        const arrayBuffer = await res.arrayBuffer();
        const numRows = arrayBuffer.byteLength / 16;
        const data: TileData = { key, interleavedBuffer: arrayBuffer, numRows };
        node.tileData = data;
        return data;
      })
      .catch(e => {
        console.error("Failed to load tile", key, e);
        return null;
      });

    this.fetchCache.set(key, promise);
    return promise;
  }

  private traverseTiles(node: TileNode, frustum: THREE.Frustum, maxZoom: number, visibleTiles: TileData[]) {
    if (!node.intersects(frustum)) return;

    let renderParent = true;
    let allIntersectingLoaded = true;
    let hasIntersectingChildren = false;

    if (node.zoom < maxZoom) {
      if (!node.children) this.createChildren(node);
      if (node.children) {
        for (const child of node.children) {
          if (child.intersects(frustum)) {
            hasIntersectingChildren = true;
            if (!child.tileData) {
              allIntersectingLoaded = false;
              const key = `${child.zoom}/${child.x}/${child.y}/${child.z}`;
              if (!this.fetchCache.has(key)) {
                this.loadTile(child);
              }
            }
          }
        }

        if (hasIntersectingChildren) {
          if (allIntersectingLoaded || !node.tileData) {
            renderParent = false;
            for (const child of node.children) {
              this.traverseTiles(child, frustum, maxZoom, visibleTiles);
            }
          }
        }
      }
    }

    if (renderParent) {
      if (!node.tileData) {
        const key = `${node.zoom}/${node.x}/${node.y}/${node.z}`;
        if (!this.fetchCache.has(key)) {
          this.loadTile(node);
        }
      } else {
        node.lastAccessFrame = this.currentFrame;
        visibleTiles.push(node.tileData);
      }
    }
  }

  public async getVisibleTiles(frustum: THREE.Frustum, maxZoom: number): Promise<TileData[]> {
    this.currentFrame++;
    if (!this.root) return [];
    
    const visibleTiles: TileData[] = [];
    this.traverseTiles(this.root, frustum, maxZoom, visibleTiles);

    this.activeTiles = visibleTiles;
    this.evictStaleTiles();
    return visibleTiles;
  }

  private evictStaleTiles() {
    let loadedCount = 0;
    const loadedNodes: TileNode[] = [];
    
    const traverse = (n: TileNode) => {
      if (n.tileData) {
        loadedCount++;
        loadedNodes.push(n);
      }
      if (n.children) n.children.forEach(traverse);
    };
    
    if (this.root) traverse(this.root);

    if (loadedCount <= this.maxCacheSize) return;

    loadedNodes.sort((a, b) => a.lastAccessFrame - b.lastAccessFrame);
    
    const excess = loadedCount - this.maxCacheSize;
    let evicted = 0;
    
    for (const node of loadedNodes) {
      if (evicted >= excess) break;
      if (node.lastAccessFrame === this.currentFrame) continue;
      
      const key = `${node.zoom}/${node.x}/${node.y}/${node.z}`;
      this.fetchCache.delete(key);
      node.tileData = null; 
      evicted++;
    }
  }

  private createChildren(node: TileNode) {
    const { minX, minY, minZ, maxX, maxY, maxZ } = node.bounds;
    const midX = (minX + maxX) / 2;
    const midY = (minY + maxY) / 2;
    const midZ = (minZ + maxZ) / 2;

    const zoom = node.zoom + 1;
    const x = node.x * 2;
    const y = node.y * 2;
    const z = node.z * 2;

    const children = [];
    for (let i = 0; i < 8; i++) {
      const cx = x + ((i & 1) ? 1 : 0);
      const cy = y + ((i & 2) ? 1 : 0);
      const cz = z + ((i & 4) ? 1 : 0);
      const key = `${zoom}/${cx}/${cy}/${cz}`;
      
      if (this.validTiles.has(key)) {
        const c_minX = (i & 1) ? midX : minX;
        const c_maxX = (i & 1) ? maxX : midX;
        const c_minY = (i & 2) ? midY : minY;
        const c_maxY = (i & 2) ? maxY : midY;
        const c_minZ = (i & 4) ? midZ : minZ;
        const c_maxZ = (i & 4) ? maxZ : midZ;
        
        children.push(new TileNode(zoom, cx, cy, cz, {
          minX: c_minX, minY: c_minY, minZ: c_minZ,
          maxX: c_maxX, maxY: c_maxY, maxZ: c_maxZ
        }));
      }
    }
    node.children = children.length > 0 ? children : null;
  }
}

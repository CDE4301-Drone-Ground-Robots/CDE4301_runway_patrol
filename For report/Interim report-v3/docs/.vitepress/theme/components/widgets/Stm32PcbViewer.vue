<script setup lang="ts">
import { onBeforeUnmount, onMounted, ref, watch } from 'vue'
import modelUrl from '@docs/report/members/gabriel/assets/models/pcb-stm32.glb'
import topViewUrl from '@docs/report/members/gabriel/assets/images/pcb-carrier-top.png'
import schematicUrl from '@docs/report/members/gabriel/assets/images/pcb-schematic.png'

type ViewMode = '3d' | 'top2d' | 'schematic'

interface HotspotSpec {
  id: string
  label: string
  pins: string
  pos: [number, number, number]
}

interface ProjectedHotspot extends HotspotSpec {
  x: number
  y: number
  visible: boolean
}

const HOTSPOTS: HotspotSpec[] = [
  { id: 'j2', label: 'J2 · CAN', pins: 'PB8 RX, PB9 TX, 3V3, GND', pos: [0.192, 0.01, 0.088] },
  { id: 'j1', label: 'J1 · IMU', pins: 'PB6 SCL, PB7 SDA, 3V3, GND', pos: [0.192, 0.01, 0.102] },
  { id: 'j3', label: 'J3 · BMS', pins: 'PA9 TX, PA10 RX, GND', pos: [0.192, 0.01, 0.115] },
  { id: 'j4', label: 'J4 · Relay', pins: 'PC0 IN, 5V, GND', pos: [0.104, 0.01, 0.103] },
  { id: 'j5', label: 'J5 · Stepper', pins: 'PC2 PUL−, PC3 DIR−, 5V', pos: [0.104, 0.01, 0.116] },
  { id: 'nucleo', label: 'Nucleo-F446RE', pins: 'CN7 / CN10 Morpho & Arduino headers', pos: [0.148, 0.004, 0.105] }
]

const mode = ref<ViewMode>('3d')
const showLabels = ref(true)
const autoSpin = ref(false)
const activePreset = ref<'iso' | 'top' | 'bottom' | 'focus'>('iso')
const selectedId = ref<string | null>(null)
const zoomed2d = ref(false)
const status = ref<'idle' | 'loading' | 'ready' | 'error'>('idle')
const projected = ref<ProjectedHotspot[]>(HOTSPOTS.map((h) => ({ ...h, x: 0, y: 0, visible: false })))

const rootEl = ref<HTMLDivElement>()
const stageEl = ref<HTMLDivElement>()

let cleanup = () => {}
let moveCamera: ((preset: 'iso' | 'top' | 'bottom', focusOffset?: [number, number, number]) => void) | null = null
let setSpinFn: ((on: boolean) => void) | null = null
let setPausedFn: ((paused: boolean) => void) | null = null
let resizeFn: (() => void) | null = null
let modelCenter: [number, number, number] = [0.1495, 0.0034, 0.1025]

function selectPreset(preset: 'iso' | 'top' | 'bottom') {
  activePreset.value = preset
  selectedId.value = null
  autoSpin.value = false
  setSpinFn?.(false)
  moveCamera?.(preset)
}

function focusHotspot(spot: HotspotSpec) {
  if (selectedId.value === spot.id) {
    selectPreset('iso')
    return
  }
  selectedId.value = spot.id
  activePreset.value = 'focus'
  autoSpin.value = false
  setSpinFn?.(false)
  moveCamera?.('iso', [
    spot.pos[0] - modelCenter[0],
    spot.pos[1] - modelCenter[1],
    spot.pos[2] - modelCenter[2]
  ])
}

function toggleSpin() {
  autoSpin.value = !autoSpin.value
  setSpinFn?.(autoSpin.value)
}

function switchMode(next: ViewMode) {
  mode.value = next
  zoomed2d.value = false
  setPausedFn?.(next !== '3d')
  if (next === '3d') {
    requestAnimationFrame(() => resizeFn?.())
  }
}

async function startThree() {
  if (status.value !== 'idle') return
  status.value = 'loading'
  const THREE = await import('three')
  const { GLTFLoader } = await import('three/examples/jsm/loaders/GLTFLoader.js')
  const { OrbitControls } = await import('three/examples/jsm/controls/OrbitControls.js')
  const { RoomEnvironment } = await import('three/examples/jsm/environments/RoomEnvironment.js')
  const { MeshoptDecoder } = await import('three/examples/jsm/libs/meshopt_decoder.module.js')

  const el = stageEl.value
  if (!el) return

  const renderer = new THREE.WebGLRenderer({ antialias: true, alpha: true })
  renderer.setPixelRatio(Math.min(window.devicePixelRatio || 1, 2))
  renderer.outputColorSpace = THREE.SRGBColorSpace
  renderer.toneMapping = THREE.ACESFilmicToneMapping
  renderer.toneMappingExposure = 1.28
  el.appendChild(renderer.domElement)

  const scene = new THREE.Scene()
  const pmrem = new THREE.PMREMGenerator(renderer)
  const env = pmrem.fromScene(new RoomEnvironment(), 0.04)
  scene.environment = env.texture

  // Balanced studio lighting for both top silkscreen/traces and bottom copper layer
  const hemi = new THREE.HemisphereLight(0xf4f7ff, 0x263242, 0.9)
  scene.add(hemi)
  const topKey = new THREE.DirectionalLight(0xffffff, 1.9)
  topKey.position.set(0.45, 2.4, 0.85)
  scene.add(topKey)
  const bottomFill = new THREE.DirectionalLight(0xdbeafe, 1.35)
  bottomFill.position.set(-0.4, -2.2, -0.6)
  scene.add(bottomFill)

  const camera = new THREE.PerspectiveCamera(34, 1, 0.001, 50)
  const controls = new OrbitControls(camera, renderer.domElement)
  controls.enableDamping = true
  controls.dampingFactor = 0.08
  controls.autoRotate = false
  controls.autoRotateSpeed = 1.6

  // Stop auto-spin as soon as the user drags
  controls.addEventListener('start', () => {
    if (autoSpin.value) {
      autoSpin.value = false
      controls.autoRotate = false
    }
  })

  let modelSize = 0.12
  const centerVec = new THREE.Vector3()
  const localHotspots: { spec: HotspotSpec; vec: InstanceType<typeof THREE.Vector3> }[] = []

  // Smooth camera transition state
  let anim: {
    startPos: InstanceType<typeof THREE.Vector3>
    endPos: InstanceType<typeof THREE.Vector3>
    startTarget: InstanceType<typeof THREE.Vector3>
    endTarget: InstanceType<typeof THREE.Vector3>
    t0: number
    dur: number
  } | null = null

  moveCamera = (preset, focusOffset) => {
    const startPos = camera.position.clone()
    const startTarget = controls.target.clone()
    const endTarget = focusOffset ? new THREE.Vector3(...focusOffset) : new THREE.Vector3(0, 0, 0)
    const endPos = new THREE.Vector3()

    if (focusOffset) {
      endPos.set(endTarget.x + modelSize * 0.22, endTarget.y + modelSize * 0.45, endTarget.z + modelSize * 0.34)
    } else if (preset === 'top') {
      endPos.set(0, modelSize * 1.12, modelSize * 0.001)
    } else if (preset === 'bottom') {
      endPos.set(0, -modelSize * 1.12, modelSize * 0.001)
    } else {
      endPos.set(modelSize * 0.36, modelSize * 0.72, modelSize * 0.68)
    }

    anim = { startPos, endPos, startTarget, endTarget, t0: performance.now(), dur: 420 }
  }

  setSpinFn = (on: boolean) => {
    controls.autoRotate = on
  }

  let paused = false
  let frame = 0
  const projVec = new THREE.Vector3()

  const updateProjections = () => {
    if (!showLabels.value || !localHotspots.length) return
    const w = el.clientWidth
    const h = el.clientHeight
    if (!w || !h) return
    const next: ProjectedHotspot[] = []
    for (const item of localHotspots) {
      projVec.copy(item.vec).project(camera)
      const inFront = projVec.z >= -1 && projVec.z <= 1
      const x = (projVec.x * 0.5 + 0.5) * w
      const y = (-projVec.y * 0.5 + 0.5) * h
      const inBounds = x >= 8 && x <= w - 8 && y >= 8 && y <= h - 8
      next.push({ ...item.spec, x, y, visible: inFront && inBounds })
    }
    projected.value = next
  }

  const render = () => {
    if (paused) {
      frame = 0
      return
    }
    frame = requestAnimationFrame(render)
    if (anim) {
      const p = Math.min(1, (performance.now() - anim.t0) / anim.dur)
      const ease = 1 - Math.pow(1 - p, 3)
      camera.position.lerpVectors(anim.startPos, anim.endPos, ease)
      controls.target.lerpVectors(anim.startTarget, anim.endTarget, ease)
      if (p >= 1) anim = null
    }
    controls.update()
    renderer.render(scene, camera)
    updateProjections()
  }

  setPausedFn = (p: boolean) => {
    paused = p
    if (!paused && !frame && status.value === 'ready') render()
  }

  const resize = () => {
    const w = el.clientWidth
    const h = el.clientHeight || 460
    if (!w) return
    renderer.setSize(w, h)
    camera.aspect = w / h
    camera.updateProjectionMatrix()
    updateProjections()
  }
  resizeFn = resize
  const ro = new ResizeObserver(resize)
  ro.observe(el)
  resize()

  cleanup = () => {
    cancelAnimationFrame(frame)
    frame = 0
    ro.disconnect()
    controls.dispose()
    scene.traverse((o) => {
      const m = o as InstanceType<typeof THREE.Mesh>
      if (!m.isMesh) return
      m.geometry.dispose()
      for (const mat of [m.material].flat()) mat.dispose()
    })
    env.dispose()
    pmrem.dispose()
    renderer.dispose()
    renderer.domElement.remove()
  }

  try {
    const loader = new GLTFLoader().setMeshoptDecoder(MeshoptDecoder)
    const gltf = await loader.loadAsync(modelUrl)
    const model = gltf.scene

    // Improve PCB trace, pad, connector and silkscreen legibility in Three.js
    model.traverse((o) => {
      const mesh = o as InstanceType<typeof THREE.Mesh>
      if (!mesh.isMesh) return
      const mats = [mesh.material].flat() as InstanceType<typeof THREE.MeshStandardMaterial>[]
      for (const mat of mats) {
        if (!mat || !mat.isMeshStandardMaterial) continue
        if (mat.name === 'mat_0') {
          // JST-XH nylon housings (KiCad exports metalness=1, making plastic look dark)
          mat.metalness = 0.06
          mat.roughness = 0.62
        } else if (mat.name === 'mat_2') {
          // Gold-plated pads
          mat.roughness = 0.32
          mat.metalness = 0.85
          mesh.renderOrder = 2
        } else if (mat.name === 'mat_3') {
          // Copper tracks & vias under solder mask
          mat.color.setRGB(0.68, 0.78, 0.66)
          mat.roughness = 0.34
          mat.metalness = 0.55
          mesh.renderOrder = 1
        } else if (mat.name === 'mat_4') {
          // White silkscreen: always draw crisply above green solder mask
          mat.color.setRGB(0.98, 0.99, 1.0)
          mat.emissive.setRGB(0.18, 0.18, 0.18)
          mat.transparent = false
          mat.opacity = 1
          mat.depthWrite = true
          mat.polygonOffset = true
          mat.polygonOffsetFactor = -2
          mat.polygonOffsetUnits = -2
          mesh.renderOrder = 4
        } else if (mat.name === 'mat_5' || mat.name === 'mat_6') {
          // Translucent green solder mask so underlying copper traces remain readable
          mat.transparent = true
          mat.opacity = 0.58
          mat.depthWrite = false
          mat.roughness = 0.45
          mesh.renderOrder = 3
        }
      }
    })

    const box = new THREE.Box3().setFromObject(model)
    box.getCenter(centerVec)
    modelCenter = [centerVec.x, centerVec.y, centerVec.z]
    modelSize = box.getSize(new THREE.Vector3()).length()
    model.position.sub(centerVec)
    scene.add(model)

    localHotspots.length = 0
    for (const h of HOTSPOTS) {
      localHotspots.push({
        spec: h,
        vec: new THREE.Vector3(h.pos[0], h.pos[1], h.pos[2]).sub(centerVec)
      })
    }

    camera.near = modelSize / 100
    camera.far = modelSize * 100
    camera.position.set(modelSize * 0.36, modelSize * 0.72, modelSize * 0.68)
    camera.updateProjectionMatrix()
    controls.target.set(0, 0, 0)
    controls.minDistance = modelSize * 0.22
    controls.maxDistance = modelSize * 3.5

    status.value = 'ready'
    resize()
    if (mode.value === '3d') render()
  } catch (e) {
    console.error('[Stm32PcbViewer]', e)
    status.value = 'error'
  }
}

watch(showLabels, (v) => {
  if (!v) selectedId.value = null
})

onMounted(() => {
  const io = new IntersectionObserver(
    (entries) => {
      if (entries.some((e) => e.isIntersecting)) {
        io.disconnect()
        startThree()
      }
    },
    { rootMargin: '300px' }
  )
  if (rootEl.value) io.observe(rootEl.value)
  const prev = cleanup
  cleanup = () => {
    io.disconnect()
    prev()
  }
})

onBeforeUnmount(() => cleanup())
</script>

<template>
  <figure ref="rootEl" class="vp-raw pcb-viewer">
    <div class="pcb-viewer__bar">
      <div class="pcb-viewer__tabs" role="tablist" aria-label="PCB view mode">
        <button type="button" role="tab" :aria-selected="mode === '3d'" :class="['pcb-tab', { active: mode === '3d' }]" @click="switchMode('3d')">
          3D Interactive
        </button>
        <button type="button" role="tab" :aria-selected="mode === 'top2d'" :class="['pcb-tab', { active: mode === 'top2d' }]" @click="switchMode('top2d')">
          2D Top Layout
        </button>
        <button type="button" role="tab" :aria-selected="mode === 'schematic'" :class="['pcb-tab', { active: mode === 'schematic' }]" @click="switchMode('schematic')">
          2D Schematic
        </button>
      </div>

      <div v-if="mode === '3d'" class="pcb-viewer__actions" aria-label="3D camera controls">
        <button type="button" :class="['pcb-btn', { active: activePreset === 'iso' }]" @click="selectPreset('iso')">3/4 View</button>
        <button type="button" :class="['pcb-btn', { active: activePreset === 'top' }]" @click="selectPreset('top')">Top</button>
        <button type="button" :class="['pcb-btn', { active: activePreset === 'bottom' }]" @click="selectPreset('bottom')">Bottom</button>
        <button type="button" :class="['pcb-btn', { active: showLabels }]" @click="showLabels = !showLabels">
          Labels {{ showLabels ? 'On' : 'Off' }}
        </button>
        <button type="button" :class="['pcb-btn', { active: autoSpin }]" @click="toggleSpin">
          Spin {{ autoSpin ? 'On' : 'Off' }}
        </button>
      </div>

      <div v-else class="pcb-viewer__actions" aria-label="2D zoom controls">
        <button type="button" :class="['pcb-btn', { active: !zoomed2d }]" @click="zoomed2d = false">Fit</button>
        <button type="button" :class="['pcb-btn', { active: zoomed2d }]" @click="zoomed2d = true">Zoom 1.8×</button>
      </div>
    </div>

    <!-- 3D WebGL Stage -->
    <div v-show="mode === '3d'" class="pcb-viewer__stage-wrap">
      <div ref="stageEl" class="pcb-viewer__stage" role="img" aria-label="Interactive 3D model of the STM32 NUCLEO-F446RE carrier PCB">
        <p v-if="status !== 'ready'" class="pcb-viewer__status">
          {{ status === 'error' ? 'The 3D PCB model could not be loaded.' : 'Loading 3D PCB model…' }}
        </p>
      </div>

      <div v-if="status === 'ready' && showLabels" class="pcb-viewer__labels">
        <button
          v-for="spot in projected"
          :key="spot.id"
          type="button"
          v-show="spot.visible"
          :class="['pcb-hotspot', { selected: selectedId === spot.id }]"
          :style="{ transform: `translate(${spot.x}px, ${spot.y}px) translate(-50%, -125%)` }"
          :title="`${spot.label} — ${spot.pins}`"
          @click="focusHotspot(spot)"
        >
          <span class="pcb-hotspot__dot" aria-hidden="true"></span>
          <span>{{ spot.label }}</span>
        </button>
      </div>

      <div v-if="selectedId" class="pcb-viewer__callout">
        <template v-for="spot in HOTSPOTS" :key="spot.id">
          <template v-if="spot.id === selectedId">
            <strong>{{ spot.label }}</strong>
            <span class="pcb-viewer__callout-pins">{{ spot.pins }}</span>
            <button type="button" class="pcb-viewer__callout-reset" @click="selectPreset('iso')">Reset view</button>
          </template>
        </template>
      </div>
    </div>

    <!-- 2D Top Layout (crisp traces & silkscreen) -->
    <div v-if="mode === 'top2d'" :class="['pcb-viewer__2d', { zoomed: zoomed2d }]" @click="zoomed2d = !zoomed2d">
      <img :src="topViewUrl" alt="2D top copper and silkscreen layout of the STM32 carrier PCB" />
    </div>

    <!-- 2D KiCad Schematic -->
    <div v-if="mode === 'schematic'" :class="['pcb-viewer__2d pcb-viewer__2d--light', { zoomed: zoomed2d }]" @click="zoomed2d = !zoomed2d">
      <img :src="schematicUrl" alt="KiCad schematic for the STM32 NUCLEO-F446RE carrier PCB showing U1 and connectors J1 through J5" />
    </div>

    <p class="pcb-viewer__hint">
      <template v-if="mode === '3d'">
        Drag to rotate · right-drag to pan · scroll to zoom · click any connector label to inspect its pinout
      </template>
      <template v-else>
        Click image or use Zoom to inspect traces, silkscreen labels and pin numbers
      </template>
    </p>

    <figcaption class="pcb-viewer__caption">
      Figure 5.2.1b: Interactive 3D model, 2D top copper layout and KiCad schematic of the planned STM32 NUCLEO-F446RE carrier PCB (Semester 2), breaking out CAN (J2), IMU (J1), BMS (J3), relay (J4) and stepper (J5).
    </figcaption>
  </figure>
</template>

<style scoped>
.pcb-viewer {
  margin: 24px 0 32px;
  border: 1px solid var(--vp-c-divider);
  border-radius: 14px;
  background: var(--vp-c-bg-soft);
  overflow: hidden;
}

.pcb-viewer__bar {
  display: flex;
  flex-wrap: wrap;
  justify-content: space-between;
  align-items: center;
  gap: 10px;
  padding: 10px 14px;
  border-bottom: 1px solid var(--vp-c-divider);
  background: var(--vp-c-bg-alt);
}

.pcb-viewer__tabs,
.pcb-viewer__actions {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
}

.pcb-tab,
.pcb-btn {
  appearance: none;
  border: 1px solid var(--vp-c-divider);
  border-radius: 999px;
  background: var(--vp-c-bg-soft);
  color: var(--vp-c-text-2);
  font-family: inherit;
  font-size: 12px;
  font-weight: 500;
  line-height: 1.2;
  padding: 6px 12px;
  cursor: pointer;
  transition: border-color 0.15s ease, background-color 0.15s ease, color 0.15s ease;
}

.pcb-tab:hover,
.pcb-btn:hover {
  color: var(--vp-c-text-1);
  border-color: var(--vp-c-brand-1);
}

.pcb-tab.active {
  background: var(--vp-c-brand-soft);
  border-color: var(--vp-c-brand-1);
  color: var(--vp-c-brand-1);
  font-weight: 600;
}

.pcb-btn.active {
  background: rgba(95, 211, 166, 0.14);
  border-color: rgba(95, 211, 166, 0.55);
  color: #5fd3a6;
  font-weight: 600;
}

.pcb-viewer__stage-wrap {
  position: relative;
  width: 100%;
  height: 460px;
  background: radial-gradient(circle at 50% 44%, #252b36 0%, #11141a 100%);
  overflow: hidden;
}

.pcb-viewer__stage {
  position: relative;
  width: 100%;
  height: 100%;
  cursor: grab;
  touch-action: none;
}

.pcb-viewer__stage:active {
  cursor: grabbing;
}

.pcb-viewer__stage :deep(canvas) {
  display: block;
}

.pcb-viewer__status {
  position: absolute;
  inset: 0;
  display: grid;
  place-items: center;
  margin: 0;
  font-size: 14px;
  color: var(--vp-c-text-2);
}

.pcb-viewer__labels {
  position: absolute;
  inset: 0;
  pointer-events: none;
  overflow: hidden;
}

.pcb-hotspot {
  position: absolute;
  top: 0;
  left: 0;
  pointer-events: auto;
  display: inline-flex;
  align-items: center;
  gap: 5px;
  padding: 3px 8px;
  border-radius: 999px;
  border: 1px solid rgba(95, 211, 166, 0.72);
  background: rgba(15, 19, 26, 0.86);
  color: #f4f7fb;
  font-family: inherit;
  font-size: 11px;
  font-weight: 600;
  line-height: 1.3;
  white-space: nowrap;
  cursor: pointer;
  backdrop-filter: blur(6px);
  box-shadow: 0 3px 10px rgba(0, 0, 0, 0.45);
  transition: border-color 0.15s ease, background-color 0.15s ease;
}

.pcb-hotspot:hover,
.pcb-hotspot.selected {
  background: rgba(16, 185, 129, 0.24);
  border-color: #34d399;
  color: #ffffff;
}

.pcb-hotspot__dot {
  width: 6px;
  height: 6px;
  border-radius: 50%;
  background: #5fd3a6;
  flex-shrink: 0;
}

.pcb-viewer__callout {
  position: absolute;
  left: 12px;
  bottom: 12px;
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 8px;
  padding: 7px 12px;
  border-radius: 10px;
  border: 1px solid rgba(95, 211, 166, 0.45);
  background: rgba(13, 17, 23, 0.9);
  color: #f3f4f6;
  font-size: 12.5px;
  backdrop-filter: blur(8px);
}

.pcb-viewer__callout-pins {
  font-family: var(--vp-font-family-mono);
  font-size: 11.5px;
  color: #93c5fd;
}

.pcb-viewer__callout-reset {
  border: 1px solid var(--vp-c-divider);
  border-radius: 6px;
  background: rgba(255, 255, 255, 0.08);
  color: #e5e7eb;
  font-size: 11px;
  padding: 2px 8px;
  cursor: pointer;
}

.pcb-viewer__2d {
  width: 100%;
  height: 460px;
  overflow: auto;
  display: flex;
  align-items: center;
  justify-content: center;
  background: #171a21;
  padding: 14px;
  cursor: zoom-in;
}

.pcb-viewer__2d--light {
  background: #f8fafc;
}

.pcb-viewer__2d img {
  max-width: 100%;
  max-height: 100%;
  width: auto;
  height: auto;
  object-fit: contain;
  border-radius: 6px;
  transition: transform 0.2s ease;
}

.pcb-viewer__2d.zoomed {
  display: block;
  cursor: zoom-out;
}

.pcb-viewer__2d.zoomed img {
  max-width: none;
  max-height: none;
  width: 180%;
  height: auto;
}

.pcb-viewer__hint {
  margin: 0;
  padding: 8px 14px 4px;
  font-size: 12px;
  color: var(--vp-c-text-3);
  text-align: center;
}

.pcb-viewer__caption {
  margin: 0;
  padding: 4px 16px 12px;
  font-size: 13px;
  line-height: 1.5;
  color: var(--vp-c-text-2);
  text-align: center;
}

@media (max-width: 640px) {
  .pcb-viewer__stage-wrap,
  .pcb-viewer__2d {
    height: 360px;
  }
}
</style>

/*!************************************************************************
\file OrbitModel.jsx
\par Course: csd3401f26
\par Software Engineering Project 5
\date 29-12-2026
\brief
The landing page hero's model: the cat statue sample (engine/assets/samples/
cat_statue.ply) as about 40,000 coloured points, drawn on a canvas with a
depth buffer so near points hide far ones.
- On first view the points fly in from six camera positions round the
  model and settle into the statue (about 2.6 s, once).
- Then it turns slowly and leans a little toward the cursor.
- Dragging turns it; let go and it keeps spinning, then slows down.
- With reduced motion it shows the finished model still; dragging works.
- Drawing stops while the hero is off screen.
The model is kept below the element passed in clearBelowRef (the hero's
buttons) so it never sits behind them.
Point file (landing/cat-points.bin): n x 3 int16 positions (scaled to
+-32767), then n x 3 uint8 colours.
- OrbitModel({ clearBelowRef, className, label })
React component.
**************************************************************************/

import { useEffect, useRef } from 'react';
import catPointsUrl from './landing/cat-points.bin?url';

const BUILD_SECONDS = 2.6;
const CAMERA_COUNT = 6;
const IDLE_SPIN = 0.0035;        // radians per frame when nobody is dragging
const SPIN_FRICTION = 0.94;      // how quickly a flick slows down
const CURSOR_LEAN = 0.18;        // radians the model leans toward the cursor
const GAP_BELOW_BUTTONS = 40;    // CSS px between the buttons and the model's top
const GAP_ABOVE_BOTTOM = 88;     // CSS px kept free at the bottom for the hint

// Overshoots a little, then settles: the points land with a small bounce.
function easeOutBack(t) {
    const c = 1.4;
    const u = t - 1;
    return 1 + (c + 1) * u * u * u + c * u * u;
}

function OrbitModel({ clearBelowRef, className, label }) {
    const canvasRef = useRef(null);

    useEffect(() => {
        const canvas = canvasRef.current;
        const context = canvas.getContext('2d');
        const reduceMotion = window.matchMedia('(prefers-reduced-motion: reduce)').matches;

        let positions = null;
        let colours = null;
        let count = 0;
        let delays = null;       // per point: when it starts flying (0-0.35 of the build)
        let cameraOf = null;     // per point: which camera it flies from
        let radius = 1;          // furthest point from the centre, in file units
        let top = 1;             // highest point (statue standing up), in file units
        let bottom = -1;         // lowest point
        let reachXZ = 1;         // furthest point from the upright axis

        let yaw = 0.6;
        let pitch = 0.12;
        let spin = reduceMotion ? 0 : IDLE_SPIN;
        let lean = { x: 0, y: 0 };
        let leanTarget = { x: 0, y: 0 };
        let drag = null;
        let buildStart = null;
        let isVisible = true;
        let frameId = 0;
        let image = null;
        let depth = null;
        let cancelled = false;

        function resize() {
            const box = canvas.getBoundingClientRect();
            const ratio = Math.min(window.devicePixelRatio || 1, 2);
            canvas.width = Math.max(1, Math.round(box.width * ratio));
            canvas.height = Math.max(1, Math.round(box.height * ratio));
            image = context.createImageData(canvas.width, canvas.height);
            depth = new Float32Array(canvas.width * canvas.height);
            if (reduceMotion || !frameId) draw(1);
        }

        // Where the model goes: under the buttons, above the hint.
        function layout() {
            const box = canvas.getBoundingClientRect();
            const ratio = canvas.width / Math.max(1, box.width);
            let clearTop = box.height * 0.35;
            const buttons = clearBelowRef?.current;
            if (buttons) clearTop = buttons.getBoundingClientRect().bottom - box.top + GAP_BELOW_BUTTONS;
            const clearBottom = box.height - GAP_ABOVE_BOTTOM;
            const room = Math.max(120, clearBottom - clearTop);
            // Fit the standing statue's height into the room (with a little
            // spare for tilting), and its width into the window.
            const scale = Math.min((room * 0.9) / (top - bottom), (box.width * 0.42) / reachXZ);
            return {
                centreX: (box.width / 2) * ratio,
                centreY: (clearTop + room * 0.05 + top * scale) * ratio,
                scale: scale * ratio,
                dot: Math.max(1, Math.round(ratio * Math.min(1.6, room / 380))),
            };
        }

        function draw(buildProgress) {
            if (!count || !image) return;
            const width = canvas.width;
            const height = canvas.height;
            const pixels = image.data;
            pixels.fill(0);
            depth.fill(Infinity);

            const { centreX, centreY, scale, dot } = layout();
            const turnYaw = yaw + lean.x;
            const turnPitch = pitch + lean.y;
            const cy = Math.cos(turnYaw), sy = Math.sin(turnYaw);
            const cp = Math.cos(turnPitch), sp = Math.sin(turnPitch);
            const reach = dot - 1;

            for (let i = 0; i < count; i++) {
                // The file's y points down; flip it so the statue stands up.
                let x = positions[i * 3];
                let y = -positions[i * 3 + 1];
                let z = positions[i * 3 + 2];

                if (buildProgress < 1) {
                    const local = Math.min(1, Math.max(0, (buildProgress - delays[i]) / 0.65));
                    const angle = (cameraOf[i] / CAMERA_COUNT) * Math.PI * 2;
                    const fromX = Math.cos(angle) * radius * 2.4;
                    const fromY = radius * (cameraOf[i] % 2 ? 0.9 : 0.2);
                    const fromZ = Math.sin(angle) * radius * 2.4;
                    const eased = easeOutBack(local);
                    x = fromX + (x - fromX) * eased;
                    y = fromY + (y - fromY) * eased;
                    z = fromZ + (z - fromZ) * eased;
                    if (local === 0) continue;
                }

                const x1 = x * cy + z * sy;
                const z1 = -x * sy + z * cy;
                const y2 = y * cp - z1 * sp;
                const z2 = y * sp + z1 * cp;
                const px = Math.round(centreX + x1 * scale);
                const py = Math.round(centreY - y2 * scale);

                for (let dy = -reach; dy <= reach + 1; dy++) {
                    const row = py + dy;
                    if (row < 0 || row >= height) continue;
                    for (let dx = -reach; dx <= reach + 1; dx++) {
                        const column = px + dx;
                        if (column < 0 || column >= width) continue;
                        const k = row * width + column;
                        if (z2 < depth[k]) {
                            depth[k] = z2;
                            const o = k * 4;
                            pixels[o] = colours[i * 3];
                            pixels[o + 1] = colours[i * 3 + 1];
                            pixels[o + 2] = colours[i * 3 + 2];
                            pixels[o + 3] = 255;
                        }
                    }
                }
            }
            context.putImageData(image, 0, 0);
        }

        function frame(time) {
            frameId = 0;
            if (cancelled || !isVisible) return;
            if (buildStart === null) buildStart = time;
            const buildProgress = Math.min(1, (time - buildStart) / (BUILD_SECONDS * 1000));

            if (!drag) {
                yaw += spin;
                // A flick slows back down to the idle turn.
                spin = IDLE_SPIN + (spin - IDLE_SPIN) * SPIN_FRICTION;
            }
            lean.x += (leanTarget.x - lean.x) * 0.06;
            lean.y += (leanTarget.y - lean.y) * 0.06;

            draw(buildProgress);
            frameId = requestAnimationFrame(frame);
        }

        function start() {
            if (reduceMotion) { draw(1); return; }
            if (!frameId && isVisible) frameId = requestAnimationFrame(frame);
        }

        function onPointerDown(event) {
            drag = { x: event.clientX, y: event.clientY, time: performance.now() };
            canvas.setPointerCapture(event.pointerId);
        }

        function onPointerMove(event) {
            const box = canvas.getBoundingClientRect();
            leanTarget = {
                x: ((event.clientX - box.left) / box.width - 0.5) * CURSOR_LEAN,
                y: ((event.clientY - box.top) / box.height - 0.5) * CURSOR_LEAN * 0.6,
            };
            if (!drag) return;
            const dx = event.clientX - drag.x;
            const dy = event.clientY - drag.y;
            yaw += dx * 0.008;
            pitch = Math.max(-0.9, Math.min(0.9, pitch + dy * 0.005));
            spin = dx * 0.008;
            drag = { x: event.clientX, y: event.clientY, time: performance.now() };
            if (reduceMotion) draw(1);
        }

        function onPointerUp() {
            drag = null;
            if (reduceMotion) spin = 0;
        }

        function onPointerLeave() {
            leanTarget = { x: 0, y: 0 };
        }

        canvas.addEventListener('pointerdown', onPointerDown);
        canvas.addEventListener('pointermove', onPointerMove);
        canvas.addEventListener('pointerup', onPointerUp);
        canvas.addEventListener('pointercancel', onPointerUp);
        canvas.addEventListener('pointerleave', onPointerLeave);

        const resizeObserver = new ResizeObserver(resize);
        resizeObserver.observe(canvas);

        const visibilityObserver = new IntersectionObserver(([entry]) => {
            isVisible = entry.isIntersecting;
            if (isVisible) start();
        });
        visibilityObserver.observe(canvas);

        fetch(catPointsUrl)
            .then((response) => response.arrayBuffer())
            .then((buffer) => {
                if (cancelled) return;
                count = Math.floor(buffer.byteLength / 9);
                positions = new Int16Array(buffer, 0, count * 3);
                colours = new Uint8Array(buffer, count * 6, count * 3);
                delays = new Float32Array(count);
                cameraOf = new Uint8Array(count);
                let furthest = 0;
                let highest = -Infinity, lowest = Infinity, widest = 0;
                for (let i = 0; i < count; i++) {
                    delays[i] = Math.random() * 0.35;
                    cameraOf[i] = i % CAMERA_COUNT;
                    const x = positions[i * 3], y = -positions[i * 3 + 1], z = positions[i * 3 + 2];
                    furthest = Math.max(furthest, Math.sqrt(x * x + y * y + z * z));
                    highest = Math.max(highest, y);
                    lowest = Math.min(lowest, y);
                    widest = Math.max(widest, Math.sqrt(x * x + z * z));
                }
                radius = furthest || 1;
                top = highest;
                bottom = lowest;
                reachXZ = widest || 1;
                start();
            })
            .catch(() => {
                // No points: the hero still reads fine without the model.
            });

        return () => {
            cancelled = true;
            if (frameId) cancelAnimationFrame(frameId);
            resizeObserver.disconnect();
            visibilityObserver.disconnect();
            canvas.removeEventListener('pointerdown', onPointerDown);
            canvas.removeEventListener('pointermove', onPointerMove);
            canvas.removeEventListener('pointerup', onPointerUp);
            canvas.removeEventListener('pointercancel', onPointerUp);
            canvas.removeEventListener('pointerleave', onPointerLeave);
        };
    }, [clearBelowRef]);

    return <canvas ref={canvasRef} className={className} role="img" aria-label={label} />;
}

export default OrbitModel;

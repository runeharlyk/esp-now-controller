<script lang="ts">
  // A square joystick pad. x/y are normalized -1000..1000 (0 = centered);
  // +y is rendered upward. Also shows the live raw ADC pair underneath.
  let {
    label,
    x = 0,
    y = 0,
    rawX = 0,
    rawY = 0,
    pressed = false,
  }: {
    label: string
    x?: number
    y?: number
    rawX?: number
    rawY?: number
    pressed?: boolean
  } = $props()

  const SIZE = 200
  const PAD = 16
  const HALF = SIZE / 2
  const SPAN = HALF - PAD

  const clamp = (v: number) => Math.max(-1000, Math.min(1000, v))
  const cx = $derived(HALF + (clamp(x) / 1000) * SPAN)
  const cy = $derived(HALF - (clamp(y) / 1000) * SPAN)
</script>

<div class="stick">
  <div class="head">
    <span class="label">{label}</span>
    <span class="dot-state" class:on={pressed} title="push-switch">SW</span>
  </div>

  <svg viewBox="0 0 {SIZE} {SIZE}" width={SIZE} height={SIZE} class="pad">
    <rect x="1" y="1" width={SIZE - 2} height={SIZE - 2} rx="14" class="bezel" />
    <line x1={HALF} y1={PAD} x2={HALF} y2={SIZE - PAD} class="grid" />
    <line x1={PAD} y1={HALF} x2={SIZE - PAD} y2={HALF} class="grid" />
    <circle cx={HALF} cy={HALF} r={SPAN} class="ring" />
    <line x1={HALF} y1={HALF} x2={cx} y2={cy} class="stem" />
    <circle {cx} {cy} r="14" class="knob" class:pressed />
  </svg>

  <div class="readout">
    <span>x <b>{Math.round(x)}</b></span>
    <span>y <b>{Math.round(y)}</b></span>
    <span class="raw">raw {rawX},{rawY}</span>
  </div>
</div>

<style>
  .stick {
    display: flex;
    flex-direction: column;
    gap: 8px;
    align-items: center;
  }
  .head {
    display: flex;
    justify-content: space-between;
    align-items: center;
    width: 100%;
  }
  .label { font-weight: 600; letter-spacing: 0.02em; }
  .dot-state {
    font-size: 11px;
    padding: 2px 7px;
    border-radius: 6px;
    background: #2a2f3a;
    color: #6b7280;
    border: 1px solid #3a404d;
  }
  .dot-state.on {
    background: #16a34a;
    color: #eafff0;
    border-color: #16a34a;
  }
  .pad { display: block; touch-action: none; }
  .bezel { fill: #11141b; stroke: #2a303c; stroke-width: 2; }
  .grid { stroke: #232936; stroke-width: 1; }
  .ring { fill: none; stroke: #232936; stroke-width: 1; stroke-dasharray: 3 4; }
  .stem { stroke: #3b82f6; stroke-width: 2; }
  .knob { fill: #3b82f6; stroke: #93c5fd; stroke-width: 2; transition: fill 0.1s; }
  .knob.pressed { fill: #16a34a; stroke: #86efac; }
  .readout {
    display: flex;
    gap: 12px;
    font-size: 13px;
    color: #9aa4b2;
    font-variant-numeric: tabular-nums;
  }
  .readout b { color: #e6e9ef; }
  .raw { color: #5b6472; }
</style>

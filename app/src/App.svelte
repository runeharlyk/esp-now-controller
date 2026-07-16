<script lang="ts">
  import { device } from './device.svelte'
  import Joystick from './Joystick.svelte'
  import Calibration from './Calibration.svelte'
  import Console from './Console.svelte'
  import { BTN_LEFT, BTN_RIGHT } from './protocol'

  const tlm = $derived(device.tlm)
  const n = $derived(tlm?.n ?? [0, 0, 0, 0])
  const raw = $derived(tlm?.raw ?? [0, 0, 0, 0])
  const btn = $derived(tlm?.btn ?? 0)
</script>

<header>
  <div class="brand">
    <h1>ESP-NOW Controller</h1>
    <span class="sub">joystick tester &amp; calibration</span>
  </div>

  <div class="status">
    {#if device.connected}
      <span class="pill ok">● {device.fw || 'connected'}</span>
      <span class="pill">{device.rate} fps</span>
      <button class="ghost" onclick={() => device.disconnect()}>Disconnect</button>
    {:else}
      <button class="primary" disabled={device.connecting} onclick={() => device.connect()}>
        {device.connecting ? 'Connecting…' : 'Connect device'}
      </button>
    {/if}
  </div>
</header>

{#if !device.connected && !device.supported}
  <div class="notice err">
    This browser has no Web Serial API. Open the app in <b>Chrome</b> or
    <b>Edge</b> (desktop) over <b>https</b> or <b>localhost</b>.
  </div>
{:else if !device.connected}
  <div class="notice">
    Click <b>Connect device</b> and pick the controller's USB serial port to begin.
  </div>
{/if}

<main>
  <section class="panel viz">
    <h2>Live joysticks</h2>
    <div class="sticks">
      <Joystick
        label="Left"
        x={n[0]}
        y={n[1]}
        rawX={raw[0]}
        rawY={raw[1]}
        pressed={(btn & BTN_LEFT) !== 0}
      />
      <Joystick
        label="Right"
        x={n[2]}
        y={n[3]}
        rawX={raw[2]}
        rawY={raw[3]}
        pressed={(btn & BTN_RIGHT) !== 0}
      />
    </div>
    <div class="seq">seq {tlm?.seq ?? 0}</div>
  </section>

  <Calibration />

  <div class="console-wrap">
    <Console />
  </div>
</main>

<style>
  header {
    display: flex;
    justify-content: space-between;
    align-items: center;
    flex-wrap: wrap;
    gap: 12px;
    padding-bottom: 16px;
    border-bottom: 1px solid #1e2430;
    margin-bottom: 18px;
  }
  .brand h1 { margin: 0; font-size: 19px; }
  .brand .sub { color: #6b7280; font-size: 13px; }
  .status { display: flex; align-items: center; gap: 10px; }
  .pill {
    font-size: 12px;
    padding: 4px 10px;
    border-radius: 999px;
    background: #1a1f29;
    border: 1px solid #2a303c;
    color: #9aa4b2;
    font-variant-numeric: tabular-nums;
  }
  .pill.ok { color: #4ade80; border-color: #14532d; background: #0f1f15; }
  .notice {
    background: #11151d;
    border: 1px solid #2a303c;
    border-radius: 8px;
    padding: 12px 14px;
    color: #9aa4b2;
    font-size: 13px;
    margin-bottom: 18px;
  }
  .notice.err { border-color: #7f1d1d; color: #fca5a5; }
  main {
    display: grid;
    grid-template-columns: minmax(0, 1.2fr) minmax(0, 1fr);
    gap: 18px;
    align-items: start;
  }
  .panel {
    background: #11141b;
    border: 1px solid #1e2430;
    border-radius: 12px;
    padding: 18px;
  }
  .viz h2, :global(.panel h2) { margin: 0 0 14px; font-size: 15px; color: #cbd5e1; }
  .sticks { display: flex; gap: 24px; flex-wrap: wrap; justify-content: center; }
  .seq {
    text-align: center;
    margin-top: 12px;
    color: #5b6472;
    font-size: 12px;
    font-variant-numeric: tabular-nums;
  }
  .console-wrap { grid-column: 1 / -1; }
  @media (max-width: 820px) {
    main { grid-template-columns: 1fr; }
  }
</style>

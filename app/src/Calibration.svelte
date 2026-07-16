<script lang="ts">
  import { untrack } from 'svelte'
  import { device, AXIS_NAMES } from './device.svelte'

  const cfg = $derived(device.config)

  // Local copies for the sliders/inputs, kept in sync when the device reports.
  let deadzone = $state(80)
  let streamHz = $state(30)
  $effect(() => {
    if (cfg) {
      deadzone = cfg.dz
      streamHz = cfg.hz
    }
  })

  // While capturing, track the raw extremes we've observed as a live guide.
  let obs = $state<{ min: number; max: number }[]>(
    Array.from({ length: 4 }, () => ({ min: 4095, max: 0 })),
  )
  $effect(() => {
    const t = device.tlm
    if (!cfg?.cal || !t) return
    // Read+write obs untracked so this effect only re-runs on new telemetry,
    // not on its own write (which would trip the effect-loop guard).
    untrack(() => {
      obs = obs.map((o, i) => ({
        min: Math.min(o.min, t.raw[i]),
        max: Math.max(o.max, t.raw[i]),
      }))
    })
  })

  function startCal() {
    obs = Array.from({ length: 4 }, () => ({ min: 4095, max: 0 }))
    device.send('cal start')
  }

  function inverted(i: number): boolean {
    return cfg ? ((cfg.inv >> i) & 1) === 1 : false
  }
</script>

<section class="panel">
  <h2>Calibration & tuning</h2>

  {#if !device.connected}
    <p class="muted">Connect to a device to configure it.</p>
  {:else if !cfg}
    <p class="muted">Waiting for config…</p>
  {:else}
    <div class="cal-flow">
      <p class="muted">
        1. <b>Start capture</b> &nbsp;2. sweep both sticks to every corner
        &nbsp;3. release and <b>Set center</b> &nbsp;4. <b>Stop</b>, then <b>Save</b>.
      </p>
      <div class="btn-row">
        {#if cfg.cal}
          <button class="warn" onclick={() => device.send('cal stop')}>Stop capture</button>
        {:else}
          <button onclick={startCal}>Start capture</button>
        {/if}
        <button onclick={() => device.send('cal center')}>Set center</button>
        <button class="primary" onclick={() => device.send('cal save')}>Save</button>
        <button class="ghost" onclick={() => device.send('reset')}>Reset</button>
      </div>
      {#if cfg.cal}
        <p class="capturing">● capturing — move the sticks through their full range</p>
      {/if}
    </div>

    <table class="axes">
      <thead>
        <tr><th>axis</th><th>min</th><th>center</th><th>max</th><th>invert</th></tr>
      </thead>
      <tbody>
        {#each AXIS_NAMES as name, i (name)}
          <tr>
            <td class="name">{name.toUpperCase()}</td>
            <td>{cfg.cal ? obs[i].min : cfg.axis[i].min}</td>
            <td>{cfg.axis[i].c}</td>
            <td>{cfg.cal ? obs[i].max : cfg.axis[i].max}</td>
            <td>
              <input
                type="checkbox"
                checked={inverted(i)}
                onchange={() => device.send(`invert ${name} ${inverted(i) ? 0 : 1}`)}
              />
            </td>
          </tr>
        {/each}
      </tbody>
    </table>

    <div class="field">
      <label for="dz">Deadzone <b>{deadzone}</b></label>
      <input
        id="dz"
        type="range"
        min="0"
        max="500"
        bind:value={deadzone}
        onchange={() => device.send(`deadzone ${deadzone}`)}
      />
    </div>

    <div class="field">
      <label for="hz">Stream rate <b>{streamHz} Hz</b></label>
      <input
        id="hz"
        type="range"
        min="1"
        max="100"
        bind:value={streamHz}
        onchange={() => device.send(`streamhz ${streamHz}`)}
      />
    </div>
  {/if}
</section>

<style>
  .panel { display: flex; flex-direction: column; gap: 14px; }
  h2 { margin: 0; font-size: 15px; color: #cbd5e1; }
  .muted { color: #6b7280; font-size: 13px; margin: 0; }
  .cal-flow { display: flex; flex-direction: column; gap: 8px; }
  .btn-row { display: flex; flex-wrap: wrap; gap: 8px; }
  .capturing { color: #f59e0b; font-size: 13px; margin: 0; }
  table.axes { width: 100%; border-collapse: collapse; font-size: 13px; }
  .axes th { text-align: left; color: #6b7280; font-weight: 500; padding: 4px 6px; }
  .axes td { padding: 4px 6px; border-top: 1px solid #1e2430; font-variant-numeric: tabular-nums; }
  .axes td.name { font-weight: 600; color: #93c5fd; }
  .field { display: flex; flex-direction: column; gap: 4px; }
  .field label { font-size: 13px; color: #9aa4b2; }
  .field b { color: #e6e9ef; }
  input[type='range'] { width: 100%; accent-color: #3b82f6; }
</style>

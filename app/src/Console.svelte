<script lang="ts">
  import { device } from './device.svelte'

  let input = $state('')
  let logEl: HTMLDivElement | undefined

  const quick = ['help', 'get', 'save', 'stream on', 'stream off']

  function submit(e: Event) {
    e.preventDefault()
    if (!input.trim()) return
    device.send(input)
    input = ''
  }

  // Autoscroll to the newest line whenever the log grows.
  $effect(() => {
    device.logs.length
    if (logEl) logEl.scrollTop = logEl.scrollHeight
  })
</script>

<section class="panel">
  <div class="bar">
    <h2>Console</h2>
    <button class="ghost sm" onclick={() => device.clearLog()}>clear</button>
  </div>

  <div class="log" bind:this={logEl}>
    {#each device.logs as entry (entry.ts + entry.text)}
      <div class="line {entry.kind}">{entry.text}</div>
    {/each}
  </div>

  <div class="quick">
    {#each quick as q (q)}
      <button class="chip" disabled={!device.connected} onclick={() => device.send(q)}>{q}</button>
    {/each}
  </div>

  <form onsubmit={submit}>
    <input
      type="text"
      placeholder="type a command, e.g. deadzone 120"
      bind:value={input}
      disabled={!device.connected}
    />
    <button class="primary" disabled={!device.connected}>send</button>
  </form>
</section>

<style>
  .panel { display: flex; flex-direction: column; gap: 10px; height: 100%; }
  .bar { display: flex; justify-content: space-between; align-items: center; }
  h2 { margin: 0; font-size: 15px; color: #cbd5e1; }
  .log {
    flex: 1;
    min-height: 220px;
    max-height: 360px;
    overflow-y: auto;
    background: #0c0e14;
    border: 1px solid #1e2430;
    border-radius: 8px;
    padding: 8px 10px;
    font-family: ui-monospace, "Cascadia Code", Consolas, monospace;
    font-size: 12.5px;
    line-height: 1.5;
  }
  .line { white-space: pre-wrap; word-break: break-word; }
  .line.tx  { color: #60a5fa; }
  .line.ok  { color: #4ade80; }
  .line.err { color: #f87171; }
  .line.log { color: #cbd5e1; }
  .line.cfg { color: #c084fc; }
  .line.info { color: #94a3b8; }
  .line.dev { color: #6b7280; }
  .quick { display: flex; flex-wrap: wrap; gap: 6px; }
  .chip {
    font-size: 12px;
    padding: 3px 9px;
    background: #1a1f29;
    border: 1px solid #2a303c;
    border-radius: 999px;
    color: #9aa4b2;
  }
  form { display: flex; gap: 8px; }
  input[type='text'] {
    flex: 1;
    background: #0c0e14;
    border: 1px solid #2a303c;
    border-radius: 8px;
    padding: 8px 10px;
    color: #e6e9ef;
    font-family: ui-monospace, monospace;
    font-size: 13px;
  }
</style>

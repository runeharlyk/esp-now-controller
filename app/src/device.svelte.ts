/*
 * Device controller: owns the Web Serial connection to the ESP-NOW controller,
 * parses the JSON line protocol it emits, and exposes reactive Svelte 5 state.
 *
 * Protocol (one JSON object per line):
 *   device -> host:  {"t":"tlm",...} {"t":"cfg",...} {"t":"hello",...}
 *                    {"t":"ok"|"err"|"log","msg":"..."}
 *   host -> device:  plain text command lines (see firmware cli.c), e.g.
 *                    "get", "deadzone 80", "cal start", "stream on"
 */

const LOG_LIMIT = 400

export interface AxisCal { min: number; c: number; max: number }
export interface Config {
  dz: number          // deadzone (raw counts)
  inv: number         // invert bitmask
  hz: number          // stream rate
  cal: boolean        // calibration capture active
  axis: AxisCal[]     // [LX, LY, RX, RY]
}
export interface Telemetry {
  raw: number[]       // [LX, LY, RX, RY] raw ADC 0..4095
  n: number[]         // [LX, LY, RX, RY] normalized -1000..1000
  btn: number         // bit0 = left SW, bit1 = right SW
  seq: number
}
export interface LogEntry { kind: string; text: string; ts: number }

export const AXIS_NAMES = ['lx', 'ly', 'rx', 'ry'] as const

class Device {
  connected = $state(false)
  connecting = $state(false)
  streaming = $state(false)
  fw = $state('')
  config = $state<Config | null>(null)
  tlm = $state<Telemetry | null>(null)
  logs = $state<LogEntry[]>([])
  rate = $state(0) // telemetry frames/sec

  #port: SerialPort | null = null
  #reader: ReadableStreamDefaultReader<Uint8Array> | null = null
  #writer: WritableStreamDefaultWriter<Uint8Array> | null = null
  #buf = ''
  #rxCount = 0
  #rateTimer: ReturnType<typeof setInterval> | null = null
  #keepReading = false

  get supported(): boolean {
    return typeof navigator !== 'undefined' && 'serial' in navigator
  }

  async connect(): Promise<void> {
    if (!this.supported) {
      this.#push('err', 'Web Serial unavailable — use Chrome or Edge over https/localhost')
      return
    }
    try {
      this.connecting = true
      const port = await navigator.serial.requestPort()
      await port.open({ baudRate: 115200 })
      this.#port = port
      this.#writer = port.writable!.getWriter()
      this.connected = true
      this.#keepReading = true
      void this.#readLoop()
      this.#rateTimer = setInterval(() => {
        this.rate = this.#rxCount
        this.#rxCount = 0
      }, 1000)
      this.#push('info', 'connected')
      await this.send('get')
      await this.setStream(true)
    } catch (e: unknown) {
      this.#push('err', 'connect failed: ' + errMsg(e))
    } finally {
      this.connecting = false
    }
  }

  async disconnect(): Promise<void> {
    this.#keepReading = false
    if (this.#rateTimer) clearInterval(this.#rateTimer)
    try { await this.#reader?.cancel() } catch { /* ignore */ }
    try { this.#writer?.releaseLock() } catch { /* ignore */ }
    try { await this.#port?.close() } catch { /* ignore */ }
    this.#reader = null
    this.#writer = null
    this.#port = null
    this.connected = false
    this.streaming = false
    this.rate = 0
    this.#push('info', 'disconnected')
  }

  async send(cmd: string): Promise<void> {
    const line = cmd.trim()
    if (!line || !this.#writer) return
    await this.#writer.write(new TextEncoder().encode(line + '\n'))
    this.#push('tx', '> ' + line)
  }

  async setStream(on: boolean): Promise<void> {
    await this.send(on ? 'stream on' : 'stream off')
    this.streaming = on
  }

  clearLog(): void {
    this.logs = []
  }

  async #readLoop(): Promise<void> {
    const dec = new TextDecoder()
    while (this.#keepReading && this.#port?.readable) {
      this.#reader = this.#port.readable.getReader()
      try {
        for (;;) {
          const { value, done } = await this.#reader.read()
          if (done) break
          this.#buf += dec.decode(value, { stream: true })
          let idx: number
          while ((idx = this.#buf.indexOf('\n')) >= 0) {
            const line = this.#buf.slice(0, idx)
            this.#buf = this.#buf.slice(idx + 1)
            this.#handleLine(line)
          }
        }
      } catch {
        /* read interrupted (usually disconnect) */
      } finally {
        try { this.#reader?.releaseLock() } catch { /* ignore */ }
      }
    }
  }

  #handleLine(raw: string): void {
    const line = raw.replace(/\r$/, '').trim()
    if (!line) return

    let msg: Record<string, unknown> | null = null
    if (line.startsWith('{')) {
      try { msg = JSON.parse(line) } catch { /* not JSON */ }
    }
    if (!msg) {
      this.#push('dev', line) // e.g. ESP_LOG boot output
      return
    }

    switch (msg.t) {
      case 'tlm':
        this.tlm = msg as unknown as Telemetry
        this.#rxCount++
        break
      case 'cfg':
        this.config = msg as unknown as Config
        break
      case 'hello':
        this.fw = `${msg.fw} v${msg.ver}`
        this.#push('info', `device: ${this.fw}`)
        break
      case 'ok':  this.#push('ok',  String(msg.msg ?? '')); break
      case 'err': this.#push('err', String(msg.msg ?? '')); break
      case 'log': this.#push('log', String(msg.msg ?? '')); break
      default:    this.#push('dev', line)
    }
  }

  #push(kind: string, text: string): void {
    this.logs.push({ kind, text, ts: Date.now() })
    if (this.logs.length > LOG_LIMIT) {
      this.logs = this.logs.slice(-LOG_LIMIT)
    }
  }
}

function errMsg(e: unknown): string {
  return e instanceof Error ? e.message : String(e)
}

export const device = new Device()

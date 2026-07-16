/// <reference types="svelte" />
/// <reference types="vite/client" />

// Minimal Web Serial typings (not yet in the default DOM lib).
interface SerialPort {
  open(options: { baudRate: number }): Promise<void>
  close(): Promise<void>
  readable: ReadableStream<Uint8Array> | null
  writable: WritableStream<Uint8Array> | null
}
interface Serial {
  requestPort(options?: unknown): Promise<SerialPort>
  getPorts(): Promise<SerialPort[]>
}
interface Navigator {
  serial: Serial
}

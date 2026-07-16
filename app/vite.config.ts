import { defineConfig } from 'vite'
import { svelte } from '@sveltejs/vite-plugin-svelte'

// Base '' keeps asset paths relative so the built app can be opened from any
// path (e.g. served straight off the device or a static host).
export default defineConfig({
  base: '',
  plugins: [svelte()],
})

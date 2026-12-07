import { defineConfig, configDefaults } from "vitest/config";
import react from "@vitejs/plugin-react";

export default defineConfig({
  plugins: [react()],
  clearScreen: false,
  test: {
    // The vendored upstream suite uses node:test and must run under Node, not Vitest/jsdom.
    exclude: [...configDefaults.exclude, "**/reference/hedgehog-public-source/**/tests/**/*.test.mjs"],
  },
  server: {
    port: 1420,
    strictPort: true,
    watch: {
      ignored: ["**/src-tauri/**"],
    },
  },
});

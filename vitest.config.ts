import { configDefaults, defineConfig } from "vitest/config";
import react from "@vitejs/plugin-react";

export default defineConfig({
  plugins: [react()],
  test: {
    environment: "jsdom",
    globals: true,
    // Upstream HedgeHog OGXM viewer tests use node:test and run separately
    // through npm run test:hedgehog-view; keep Vitest focused on app tests.
    exclude: [...configDefaults.exclude, "reference/hedgehog-public-source/**"],
  },
});

import { configDefaults, defineConfig } from "vitest/config";
import react from "@vitejs/plugin-react";

export default defineConfig({
  plugins: [react()],
  test: {
    environment: "jsdom",
    globals: true,
    // Upstream OGXM tests use node:test and run separately under Node in CI.
    exclude: [...configDefaults.exclude, "reference/hedgehog-public-source/extracted/hedgehog-public-main/js/ogxm-view/tests/**"],
  },
});

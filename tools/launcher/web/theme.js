// light or dark, set before the page draws. follows the system until the button is used
{
  const system = matchMedia("(prefers-color-scheme: dark)"), root = document.documentElement;
  const apply = () => {
    root.dataset.theme = localStorage.getItem("theme") ?? (system.matches ? "dark" : "light");
    const button = document.getElementById("theme");
    if (button) button.textContent = root.dataset.theme === "dark" ? "Light" : "Dark";
    dispatchEvent(new Event("themechange"));
  };
  apply();
  system.addEventListener("change", apply);
  addEventListener("storage", apply); // another window switched
  addEventListener("DOMContentLoaded", () => {
    document.getElementById("theme").onclick = () => {
      const next = root.dataset.theme === "dark" ? "light" : "dark";
      // picking what the system has anyway goes back to following it
      if (next === (system.matches ? "dark" : "light")) localStorage.removeItem("theme"); else localStorage.setItem("theme", next);
      apply();
    };
    apply();
  });
}

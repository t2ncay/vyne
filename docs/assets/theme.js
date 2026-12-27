/* Apply the saved appearance before styles paint, including file:// previews. */
(function () {
  "use strict";
  var root = document.documentElement;
  var media = window.matchMedia("(prefers-color-scheme: dark)");
  var choice = "system";
  try { choice = localStorage.getItem("vyne-appearance") || choice; } catch (e) {}
  if (["light", "dark", "system"].indexOf(choice) === -1) choice = "system";

  function apply() {
    root.dataset.theme = choice === "system" ? (media.matches ? "dark" : "light") : choice;
    root.dataset.appearance = choice;
    root.style.colorScheme = root.dataset.theme;
    document.querySelectorAll("[data-theme-choice]").forEach(function (button) {
      button.setAttribute("aria-pressed", String(button.dataset.themeChoice === choice));
    });
  }
  apply();
  media.addEventListener("change", apply);
  window.addEventListener("storage", function (event) {
    if (event.key !== "vyne-appearance") return;
    choice = ["light", "dark", "system"].indexOf(event.newValue) !== -1 ? event.newValue : "system";
    apply();
  });
  document.addEventListener("DOMContentLoaded", function () {
    apply();
    document.querySelectorAll("[data-theme-choice]").forEach(function (button) {
      button.addEventListener("click", function () {
        choice = button.dataset.themeChoice;
        try { localStorage.setItem("vyne-appearance", choice); } catch (e) {}
        apply();
      });
    });
  });
})();

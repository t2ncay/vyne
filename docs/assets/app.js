/* ---------------------------------------------------------------------------
 * Vyne docs — client behaviour
 *   reading progress, mobile drawer, table of contents, copy buttons,
 *   back-to-top and the ⌘K command palette.
 * No external dependencies, no network requests (works from file://).
 * ------------------------------------------------------------------------- */
(function () {
  "use strict";

  var body = document.body;
  var ROOT = body.getAttribute("data-root") || "";
  var reduceMotion = window.matchMedia("(prefers-reduced-motion: reduce)").matches;
  var main = document.querySelector(".main");
  var backToTop = document.getElementById("backToTop");
  var modalScope = null;

  function trapFocus(e) {
    if (e.key !== "Tab" || !modalScope) return;
    var controls = Array.prototype.slice.call(modalScope.querySelectorAll(
      'a[href], button, input, summary, [tabindex="0"]'
    )).filter(function (el) { return !el.disabled && el.getClientRects().length; });
    if (!controls.length) return;
    var first = controls[0];
    var last = controls[controls.length - 1];
    if (e.shiftKey && (document.activeElement === first || !modalScope.contains(document.activeElement))) {
      e.preventDefault(); last.focus();
    } else if (!e.shiftKey && (document.activeElement === last || !modalScope.contains(document.activeElement))) {
      e.preventDefault(); first.focus();
    }
  }
  document.addEventListener("keydown", trapFocus);

  /* ---------------------------------------------------------------- progress */
  var progress = document.getElementById("progressBar");
  var readingPercent = document.getElementById("readingPercent");
  var readingFill = document.getElementById("readingFill");
  function updateProgress() {
    if (!progress) return;
    var h = document.documentElement;
    var max = h.scrollHeight - h.clientHeight;
    var pct = max > 0 ? (h.scrollTop / max) * 100 : 0;
    progress.style.width = pct + "%";
    if (readingPercent) readingPercent.textContent = Math.round(pct) + "%";
    if (readingFill) readingFill.style.transform = "scaleX(" + pct / 100 + ")";
    if (backToTop) backToTop.classList.toggle("visible", h.scrollTop > 600);
  }

  /* ------------------------------------------------------------ back to top */
  if (backToTop) {
    backToTop.addEventListener("click", function () {
      window.scrollTo({ top: 0, behavior: reduceMotion ? "auto" : "smooth" });
    });
  }

  /* --------------------------------------------------------- mobile drawer */
  var sidebar = document.getElementById("sidebar");
  var overlay = document.getElementById("sidebarOverlay");
  var menuToggle = document.getElementById("menuToggle");
  var sidebarClose = document.getElementById("sidebarClose");
  var drawerFocus = null;

  document.querySelectorAll("[data-nav-group]").forEach(function (group) {
    var key = "vyne-nav-" + group.dataset.navGroup;
    try {
      var saved = sessionStorage.getItem(key);
      if (!group.hasAttribute("data-current-group") && saved !== null) group.open = saved === "true";
    } catch (e) {}
    group.addEventListener("toggle", function () {
      try { sessionStorage.setItem(key, String(group.open)); } catch (e) {}
    });
  });
  var sidebarNav = document.querySelector(".sidebar-nav");
  if (sidebarNav) {
    try { sidebarNav.scrollTop = Number(sessionStorage.getItem("vyne-nav-scroll")) || 0; } catch (e) {}
    var currentLink = sidebarNav.querySelector('[aria-current="page"]');
    if (currentLink) {
      var navRect = sidebarNav.getBoundingClientRect();
      var linkRect = currentLink.getBoundingClientRect();
      if (linkRect.top < navRect.top || linkRect.bottom > navRect.bottom) {
        sidebarNav.scrollTop += linkRect.top - navRect.top - sidebarNav.clientHeight / 3;
      }
    }
    sidebarNav.addEventListener("scroll", function () {
      try { sessionStorage.setItem("vyne-nav-scroll", String(sidebarNav.scrollTop)); } catch (e) {}
    }, { passive: true });
  }

  function openDrawer() {
    if (!sidebar) return;
    if (palette && !palette.hidden) closePalette();
    drawerFocus = document.activeElement;
    sidebar.classList.add("open");
    if (overlay) overlay.hidden = false;
    body.classList.add("drawer-open");
    if (menuToggle) menuToggle.setAttribute("aria-expanded", "true");
    if (main) main.inert = true;
    if (backToTop) backToTop.inert = true;
    sidebar.inert = false;
    sidebar.setAttribute("role", "dialog");
    sidebar.setAttribute("aria-modal", "true");
    modalScope = sidebar;
    if (sidebarClose) sidebarClose.focus();
  }
  function closeDrawer() {
    if (!sidebar) return;
    var wasOpen = sidebar.classList.contains("open");
    sidebar.classList.remove("open");
    if (overlay) overlay.hidden = true;
    body.classList.remove("drawer-open");
    if (menuToggle) menuToggle.setAttribute("aria-expanded", "false");
    if (main) main.inert = false;
    if (backToTop) backToTop.inert = false;
    sidebar.inert = window.innerWidth <= 980;
    sidebar.removeAttribute("role");
    sidebar.removeAttribute("aria-modal");
    if (modalScope === sidebar) modalScope = null;
    if (wasOpen && drawerFocus && window.innerWidth <= 980) drawerFocus.focus();
  }
  if (menuToggle) menuToggle.addEventListener("click", openDrawer);
  if (sidebarClose) sidebarClose.addEventListener("click", closeDrawer);
  if (overlay) overlay.addEventListener("click", closeDrawer);

  /* --------------------------------------------------- table of contents */
  var tocList = document.getElementById("tocList");
  var tocEl = document.getElementById("toc");
  var tocMarker = document.getElementById("tocMarker");
  var mobileToc = document.getElementById("mobileToc");
  var mobileTocList = document.getElementById("mobileTocList");
  var headings = [];
  var tocLinks = [];
  var currentTocId = null;

  function updateTocMarker(ensureVisible) {
    if (!tocMarker || !tocEl || !tocEl.getClientRects().length) return;
    var active = tocList.querySelector("a.active");
    if (!active) return;
    var listRect = tocList.getBoundingClientRect();
    var activeRect = active.getBoundingClientRect();
    if (ensureVisible === true && (activeRect.top < listRect.top || activeRect.bottom > listRect.bottom)) {
      tocList.scrollTop += activeRect.top - listRect.top - tocList.clientHeight / 2 + active.offsetHeight / 2;
      activeRect = active.getBoundingClientRect();
    }
    if (activeRect.bottom <= listRect.top || activeRect.top >= listRect.bottom) {
      tocMarker.style.opacity = "0";
      return;
    }
    var inner = tocEl.querySelector(".toc-inner");
    var position = active.getBoundingClientRect().top - inner.getBoundingClientRect().top + 2;
    tocMarker.style.height = Math.max(16, active.offsetHeight - 4) + "px";
    tocMarker.style.transform = "translateY(" + Math.round(position) + "px)";
    tocMarker.style.opacity = "1";
  }

  function buildToc() {
    if (!tocList) return;
    var scope = document.querySelector(".page");
    if (!scope) return;
    headings = Array.prototype.slice.call(scope.querySelectorAll("h2[id], h3[id]"));
    tocList.innerHTML = "";
    tocLinks = [];
    if (!headings.length) {
      if (tocEl) tocEl.classList.add("toc-empty");
      if (mobileToc) mobileToc.hidden = true;
      return;
    }
    if (tocEl) tocEl.classList.remove("toc-empty");
    headings.forEach(function (h) {
      var id = h.id;
      if (!id) return;
      var title = h.textContent.trim();
      [tocList, mobileTocList].forEach(function (list) {
        if (!list) return;
        var li = document.createElement("li");
        var a = document.createElement("a");
        a.href = "#" + id;
        a.textContent = title;
        if (h.tagName === "H3") a.classList.add("is-h3");
        a.addEventListener("click", function (e) {
          e.preventDefault();
          if (mobileToc) mobileToc.open = false;
          h.setAttribute("tabindex", "-1");
          h.focus({ preventScroll: true });
          h.scrollIntoView({ behavior: reduceMotion ? "auto" : "smooth", block: "start" });
          try { history.pushState(null, "", "#" + id); } catch (error) { location.hash = id; }
          setActiveToc(id);
        });
        li.appendChild(a);
        list.appendChild(li);
        tocLinks.push(a);
      });
      var anchor = document.createElement("a");
      anchor.className = "heading-anchor";
      anchor.href = "#" + id;
      anchor.textContent = "#";
      anchor.setAttribute("aria-label", "Permalink to " + title);
      h.appendChild(anchor);
    });
  }

  function setActiveToc(id) {
    if (currentTocId === id) return;
    currentTocId = id;
    tocLinks.forEach(function (a) {
      a.classList.toggle("active", a.getAttribute("href") === "#" + id);
      if (a.classList.contains("active")) a.setAttribute("aria-current", "location");
      else a.removeAttribute("aria-current");
    });
    updateTocMarker(true);
  }
  if (tocList) tocList.addEventListener("scroll", function () { updateTocMarker(); }, { passive: true });

  var ticking = false;
  function spy() {
    ticking = false;
    var current = headings.length ? headings[0].id : null;
    var offset = (document.querySelector(".topbar") || {}).offsetHeight || 70;
    for (var i = 0; i < headings.length; i++) {
      if (headings[i].getBoundingClientRect().top <= offset + 24) current = headings[i].id;
      else break;
    }
    if (current) setActiveToc(current);
  }

  /* -------------------------------------------------------- copy buttons */
  function copyText(text) {
    if (navigator.clipboard && window.isSecureContext) {
      return navigator.clipboard.writeText(text);
    }
    return new Promise(function (resolve, reject) {
      var focused = document.activeElement;
      var ta = document.createElement("textarea");
      ta.value = text;
      ta.style.position = "fixed";
      ta.style.opacity = "0";
      document.body.appendChild(ta);
      ta.select();
      var copied = false;
      try { copied = document.execCommand("copy"); } catch (e) {}
      document.body.removeChild(ta);
      if (focused) focused.focus({ preventScroll: true });
      if (copied) resolve();
      else reject(new Error("Clipboard unavailable"));
    });
  }

  document.querySelectorAll(".copy-btn").forEach(function (btn) {
    var original = btn.innerHTML;
    var resetTimer;
    btn.setAttribute("aria-label", "Copy code example");
    btn.addEventListener("click", function () {
      var block = btn.closest(".code-block");
      var bodyEl = block && block.querySelector(".code-body");
      if (!bodyEl) return;
      clearTimeout(resetTimer);
      function feedback(success) {
        btn.classList.toggle("copied", success);
        btn.classList.toggle("copy-failed", !success);
        btn.innerHTML = success ? '<i class="fas fa-check"></i> copied' : 'Copy failed';
        if (searchStatus) searchStatus.textContent = success ? "Code copied to clipboard" : "Copy failed. Select the code and copy it manually.";
        resetTimer = setTimeout(function () {
          btn.classList.remove("copied", "copy-failed");
          btn.innerHTML = original;
        }, 1600);
      }
      copyText(bodyEl.innerText).then(function () { feedback(true); }, function () { feedback(false); });
    });
  });

  /* ------------------------------------------------------ command palette */
  var palette = document.getElementById("palette");
  var paletteInput = document.getElementById("paletteInput");
  var paletteResults = document.getElementById("paletteResults");
  var searchTrigger = document.getElementById("searchTrigger");
  var searchStatus = document.getElementById("searchStatus");
  if (searchTrigger) {
    var shortcut = searchTrigger.querySelector(".kbd");
    if (shortcut) shortcut.textContent = /Mac|iPhone|iPad/.test(navigator.platform) ? "⌘ K" : "Ctrl K";
  }
  var INDEX = window.VYNE_SEARCH || [];
  var results = [];
  var activeIndex = 0;

  function scoreEntry(entry, q) {
    var best = 0;
    if (entry.title.toLowerCase().indexOf(q) !== -1) best = Math.max(best, 90);
    if (entry.title.toLowerCase().startsWith(q)) best = Math.max(best, 120);
    for (var i = 0; i < entry.headings.length; i++) {
      var t = entry.headings[i].text.toLowerCase();
      if (t.startsWith(q)) best = Math.max(best, 80);
      else if (t.indexOf(q) !== -1) best = Math.max(best, 60);
    }
    var ti = entry.text.toLowerCase().indexOf(q);
    if (ti !== -1) best = Math.max(best, 30);
    return best;
  }

  function snippet(text, q) {
    var i = text.toLowerCase().indexOf(q);
    if (i === -1) return "";
    var start = Math.max(0, i - 40);
    return (start ? "…" : "") + text.slice(start, i + q.length + 90).trim() + "…";
  }

  function runSearch(q) {
    q = q.trim().toLowerCase();
    results = [];
    if (!q) {
      INDEX.forEach(function (entry) {
        results.push({
          label: entry.title,
          sub: entry.group,
          href: ROOT + entry.path,
        });
      });
    } else {
      var scored = [];
      INDEX.forEach(function (entry) {
        var s = scoreEntry(entry, q);
        if (!s) return;
        var href = ROOT + entry.path;
        scored.push({ s: s, label: entry.title, sub: entry.group, href: href, snip: snippet(entry.text, q) });
        for (var i = 0; i < entry.headings.length; i++) {
          var h = entry.headings[i];
          if (h.text.toLowerCase().indexOf(q) !== -1) {
            scored.push({
              s: s - 5,
              label: h.text,
              sub: entry.title,
              href: href + "#" + h.id,
              snip: snippet(entry.text, q),
            });
          }
        }
      });
      scored.sort(function (a, b) { return b.s - a.s; });
      results = scored.slice(0, 40).map(function (r) {
        return { label: r.label, sub: r.sub, href: r.href, snip: r.snip };
      });
    }
    activeIndex = 0;
    renderResults();
    if (searchStatus) searchStatus.textContent = results.length ? results.length + " search results" : "No matches. Try a page title, function name, or concept.";
  }

  function highlight(text, q) {
    var escaped = escapeHtml(text);
    if (!q) return escaped;
    var parts = [];
    var start = 0;
    var lower = text.toLowerCase();
    var match;
    while ((match = lower.indexOf(q, start)) !== -1) {
      parts.push(escapeHtml(text.slice(start, match)), "<mark>", escapeHtml(text.slice(match, match + q.length)), "</mark>");
      start = match + q.length;
    }
    parts.push(escapeHtml(text.slice(start)));
    return parts.join("");
  }

  function renderResults() {
    if (!paletteResults) return;
    if (!results.length) {
      paletteResults.innerHTML =
        '<li class="palette-empty">No matches. Try a page title, function name, or concept.</li>';
      return;
    }
    var q = (paletteInput.value || "").trim().toLowerCase();
    paletteResults.innerHTML = results
      .map(function (r, i) {
        var snip = r.snip || "";
        return (
          '<li><a class="palette-item' + (i === activeIndex ? " active" : "") +
          '" href="' + escapeHtml(r.href) + '" data-index="' + i + '">' +
          '<i class="fas fa-angle-right"></i>' +
          '<span class="palette-text"><span class="palette-label">' + highlight(r.label, q) + "</span>" +
          '<span class="palette-sub">' + highlight(r.sub, q) + "</span>" +
          (snip ? '<span class="palette-snip">' + highlight(snip, q) + "</span>" : "") +
          "</span></a></li>"
        );
      })
      .join("");
  }

  function escapeHtml(s) {
    return String(s)
      .replace(/&/g, "&amp;")
      .replace(/</g, "&lt;")
      .replace(/>/g, "&gt;")
      .replace(/"/g, "&quot;");
  }

  var lastFocused = null;
  function openPalette() {
    if (!palette) return;
    if (sidebar && sidebar.classList.contains("open")) closeDrawer();
    lastFocused = document.activeElement;
    palette.hidden = false;
    body.classList.add("palette-open");
    if (main) main.inert = true;
    if (sidebar) sidebar.inert = true;
    if (backToTop) backToTop.inert = true;
    modalScope = palette.querySelector(".palette-panel");
    if (searchTrigger) searchTrigger.setAttribute("aria-expanded", "true");
    runSearch(paletteInput.value);
    paletteInput.focus();
    paletteInput.select();
  }
  function closePalette() {
    if (!palette) return;
    palette.hidden = true;
    body.classList.remove("palette-open");
    if (main) main.inert = false;
    if (sidebar) sidebar.inert = window.innerWidth <= 980;
    if (backToTop) backToTop.inert = false;
    modalScope = null;
    if (searchTrigger) searchTrigger.setAttribute("aria-expanded", "false");
    if (lastFocused && lastFocused.focus) lastFocused.focus();
  }

  function move(delta) {
    if (!results.length) return;
    activeIndex = (activeIndex + delta + results.length) % results.length;
    renderResults();
    if (searchStatus) searchStatus.textContent = results[activeIndex].label + ", " + results[activeIndex].sub + ", result " + (activeIndex + 1) + " of " + results.length;
    var active = paletteResults.querySelector(".active");
    if (active) active.scrollIntoView({ block: "nearest" });
  }

  if (searchTrigger) searchTrigger.addEventListener("click", openPalette);
  if (palette) {
    palette.addEventListener("click", function (e) {
      if (e.target.closest("[data-close]")) closePalette();
    });
    if (paletteInput) {
      paletteInput.addEventListener("input", function () { runSearch(paletteInput.value); });
      paletteInput.addEventListener("keydown", function (e) {
        if (e.key === "ArrowDown") { e.preventDefault(); move(1); }
        else if (e.key === "ArrowUp") { e.preventDefault(); move(-1); }
        else if (e.key === "Enter") {
          e.preventDefault();
          if (results[activeIndex]) window.location.href = results[activeIndex].href;
        } else if (e.key === "Escape") { e.preventDefault(); closePalette(); }
      });
    }
    if (paletteResults) {
      paletteResults.addEventListener("click", function (e) {
        var item = e.target.closest(".palette-item");
        if (item) {
          e.preventDefault();
          window.location.href = item.getAttribute("href");
        }
      });
      paletteResults.addEventListener("mousemove", function (e) {
        var item = e.target.closest(".palette-item");
        if (!item) return;
        var idx = Number(item.getAttribute("data-index"));
        if (idx !== activeIndex) {
          activeIndex = idx;
          paletteResults.querySelectorAll(".palette-item").forEach(function (link) {
            link.classList.toggle("active", Number(link.dataset.index) === activeIndex);
          });
        }
      });
    }
  }

  document.addEventListener("keydown", function (e) {
    if ((e.metaKey || e.ctrlKey) && e.key.toLowerCase() === "k") {
      e.preventDefault();
      palette && palette.hidden ? openPalette() : closePalette();
      return;
    }
    if (e.key === "Escape") {
      if (palette && !palette.hidden) closePalette();
      else if (sidebar && sidebar.classList.contains("open")) closeDrawer();
    }
    if (e.key === "/" && !e.ctrlKey && !e.metaKey && !e.altKey && !e.target.isContentEditable && !/input|textarea|select/i.test((e.target.tagName || ""))) {
      if (palette && palette.hidden) { e.preventDefault(); openPalette(); }
    }
  });

  /* --------------------------------------------------------------- scroll */
  window.addEventListener("scroll", function () {
    if (!ticking) {
      ticking = true;
      window.requestAnimationFrame(function () {
        updateProgress();
        spy();
      });
    }
  }, { passive: true });

  window.addEventListener("resize", function () {
    if (window.innerWidth > 980 && sidebar && sidebar.classList.contains("open")) closeDrawer();
    if (sidebar && !(palette && !palette.hidden) && !sidebar.classList.contains("open")) sidebar.inert = window.innerWidth <= 980;
    updateProgress();
    updateTocMarker();
  });

  /* ---------------------------------------------------------------- init */
  buildToc();
  if (sidebar) sidebar.inert = window.innerWidth <= 980;
  updateProgress();
  spy();
  if (!reduceMotion && "IntersectionObserver" in window) {
    var revealObserver = new IntersectionObserver(function (entries) {
      entries.forEach(function (entry) {
        if (!entry.isIntersecting) return;
        entry.target.classList.add("reveal-visible");
        entry.target.classList.remove("reveal-pending");
        revealObserver.unobserve(entry.target);
      });
    }, { rootMargin: "0px 0px 40px 0px", threshold: 0 });
    document.querySelectorAll(".page .code-block, .page .table-wrap, .page .admonition, .page .api-block").forEach(function (block) {
      block.classList.add("reveal-pending");
      revealObserver.observe(block);
    });
  }
  if (document.fonts && document.fonts.ready) document.fonts.ready.then(updateTocMarker);
  if (location.hash) {
    var target = document.getElementById(location.hash.slice(1));
    if (target) setTimeout(function () {
      target.scrollIntoView({ block: "start" });
    }, 40);
  }
})();

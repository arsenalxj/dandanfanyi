(() => {
  const MOCK_ECDICT = {
    temporary: {
      word: "temporary",
      phonetic: "ˈtempərəri",
      translation: "adj. 暂时的，临时的\nn. 临时工"
    },
    cache: {
      word: "cache",
      phonetic: "kæʃ",
      translation: "n. 缓存；高速缓冲存储器\nvt. 存入缓存"
    },
    gave: {
      word: "gave",
      phonetic: "ɡeɪv",
      translation: "v. 给（give 的过去式）",
      lemma: "原形 · give /ɡɪv/\nvt. 给；让步；举办"
    },
    pragmatic: {
      word: "pragmatic",
      phonetic: "præɡˈmætɪk",
      translation: "adj. 务实的；讲求实效的"
    },
    resilient: {
      word: "resilient",
      phonetic: "rɪˈzɪliənt",
      translation: "adj. 有韧性的；能迅速恢复的"
    },
    ephemeral: {
      word: "ephemeral",
      phonetic: "ɪˈfemərəl",
      translation: "adj. 短暂的；转瞬即逝的"
    }
  };

  const dual = {
    source: "A pragmatic approach avoids blocking the main thread while keeping state transitions predictable.",
    mt: "务实的方法可以避免阻塞主线程，同时保持状态转换的可预测性。",
    ai: "务实的方案既不阻塞主线程，也能让每次状态切换清晰可控。"
  };
  const paragraphs = (text) => Array(8).fill(text).join("\n\n");
  const SCENES = {
    word: { source: "temporary", mt: MOCK_ECDICT.temporary },
    dual,
    long: { source: paragraphs(dual.source), mt: paragraphs(dual.mt), ai: paragraphs(dual.ai) },
    pdf: { source: "Apple Vision runs text recognition\nentirely on-device using the Neural En-\ngine, delivering fast bilingual OCR\nwith zero API cost." },
    mixed: {
      source: "报错: Failed to register global hotkey because the shortcut is already in use.",
      mt: "Error: Failed to register global hotkey because the shortcut is already in use."
    },
    empty: { source: "" }
  };
  const defaults = { toggle: "⌥⇧T", selection: "⌥⇧D", ocr: "⌥⇧S" };
  const prefs = {
    launchAtLogin: true, pinOnDrag: true, instantDict: true, floatingOrbEnabled: false,
    accessibilityGranted: true, screenRecordingGranted: true, mt: true, ai: true,
    hotkeys: { ...defaults },
    blacklist: ["Xcode", "VS Code", "Cursor", "Terminal", "iTerm2", "Warp", "Figma", "蛋蛋翻译"]
  };
  const byId = (id) => document.getElementById(id);
  const scenario = byId("scenario");
  const esc = (s) => String(s ?? "").replaceAll("&", "&amp;").replaceAll("<", "&lt;").replaceAll(">", "&gt;").replaceAll('"', "&quot;");
  const ICONS = {
    prev: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor"><path d="m15 18-6-6 6-6"/></svg>`,
    next: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor"><path d="m9 18 6-6-6-6"/></svg>`,
    pin: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor"><path d="M12 17v5"/><path d="M9 10.76a2 2 0 0 1-1.11 1.79l-1.78.9A2 2 0 0 0 5 15.24V16h14v-.76a2 2 0 0 0-1.11-1.79l-1.78-.9A2 2 0 0 1 15 10.76V7a1 1 0 0 1 1-1 2 2 0 0 0 0-4H8a2 2 0 0 0 0 4 1 1 0 0 1 1 1z"/></svg>`,
    ocr: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor"><path d="M3 7V5a2 2 0 0 1 2-2h2"/><path d="M17 3h2a2 2 0 0 1 2 2v2"/><path d="M21 17v2a2 2 0 0 1-2 2h-2"/><path d="M7 21H5a2 2 0 0 1-2-2v-2"/><rect x="7" y="8" width="10" height="8" rx="1.5"/></svg>`,
    settings: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor"><circle cx="12" cy="12" r="3"/><path d="M19.4 15a1.65 1.65 0 0 0 .33 1.82l.06.06a2 2 0 1 1-2.83 2.83l-.06-.06a1.65 1.65 0 0 0-1.82-.33 1.65 1.65 0 0 0-1 1.51V21a2 2 0 1 1-4 0v-.09A1.65 1.65 0 0 0 9 19.4a1.65 1.65 0 0 0-1.82.33l-.06.06a2 2 0 1 1-2.83-2.83l.06-.06a1.65 1.65 0 0 0 .33-1.82 1.65 1.65 0 0 0-1.51-1H3a2 2 0 1 1 0-4h.09A1.65 1.65 0 0 0 4.6 9a1.65 1.65 0 0 0-.33-1.82l-.06-.06a2 2 0 1 1 2.83-2.83l.06.06a1.65 1.65 0 0 0 1.82.33H9a1.65 1.65 0 0 0 1-1.51V3a2 2 0 1 1 4 0v.09a1.65 1.65 0 0 0 1 1.51 1.65 1.65 0 0 0 1.82-.33l.06-.06a2 2 0 1 1 2.83 2.83l-.06.06a1.65 1.65 0 0 0-.33 1.82V9c.26.6.85 1 1.51 1H21a2 2 0 1 1 0 4h-.09c-.66 0-1.25.4-1.51 1z"/></svg>`,
    merge: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor"><path d="M4 6h16"/><path d="M4 12h10"/><path d="M4 18h16"/><path d="m18 9 3 3-3 3"/></svg>`,
    clear: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor"><path d="M18 6 6 18"/><path d="m6 6 12 12"/></svg>`
  };

  const containsHan = (t) => /\p{Script=Han}/u.test(t);
  const isCandidate = (t) => {
    const s = t.trim();
    return !!s && s.length <= 48 && /^[A-Za-z0-9 '\-+#’]+$/.test(s) && /[A-Za-z]/.test(s) && s.split(/\s+/).length <= 4;
  };
  const mergeLines = (t) =>
    t.replace(/\r\n?/g, "\n").replace(/\n[ \t]+/g, "\n").replace(/([A-Za-z])-\n([A-Za-z])/g, "$1$2")
      .replace(/([^\n.?!。？！:：])\n(?!\n)/g, (_, ch) => (/[\u4E00-\u9FFF]/.test(ch) ? ch : ch + " "))
      .replace(/[ \t]{2,}/g, " ")
      .trim();

  const mockTranslate = (text, target) => {
    const s = text.trim();
    if (target === "zh" && s === SCENES.long.source) return SCENES.long;
    if (target === "zh" && s.includes("Neural Engine")) {
      return {
        mt: "Apple Vision 在设备端借助神经网络引擎运行文本识别，实现快速、零接口成本的双语 OCR。",
        ai: "Apple Vision 直接在本地神经网络引擎上识别文字，中英混排又快又准，零接口费用。"
      };
    }
    if (s.includes("Failed to register global hotkey")) {
      return target === "zh"
        ? { mt: "报错：注册全局快捷键失败，该组合键已被占用。", ai: "报错：全局快捷键注册失败，该组合已被其他应用占用。" }
        : { mt: "Error: Failed to register global hotkey because the shortcut is already in use.", ai: "Error: Unable to register global hotkey; shortcut is already claimed." };
    }
    if (target === "zh" && s === dual.source) return dual;
    if (target === "zh" && s.includes("ephemeral")) {
      return {
        mt: "从 SQLite 读取临时缓存条目时，应在 actor 内复用只读连接。",
        ai: "读 SQLite 临时缓存时，建议在 actor 里复用只读连接。"
      };
    }
    return target === "en"
      ? { mt: `[Aliyun MT] ${s}`, ai: `[Qwen-MT-Flash] ${s}` }
      : { mt: `【阿里云机翻】${s}`, ai: `【Qwen-MT-Flash】${s}` };
  };

  // 每次编辑创建新任务；两栏只认自己完成时的任务标识。历史快照复用不可变结果。
  function task(source, locked = null) {
    return { id: Symbol(), source, locked, target: locked || (containsHan(source) ? "en" : "zh") };
  }

  function sample({ source, mt, ai }) {
    const item = task(source);
    if (mt) item.mt = { id: item.id, value: mt };
    if (ai) item.ai = { id: item.id, value: ai };
    return item;
  }

  const toolbar = [
    ["hist-prev", "prev", "上一条 ⌘["], ["hist-next", "next", "下一条 ⌘]"],
    ["pin", "pin", "置顶 ⌘P"], ["ocr", "ocr", "截图"], ["settings", "settings", "设置"]
  ];

  class Panel {
    constructor(host, dark = false) {
      this.host = host;
      this.dark = dark;
      this.pinned = false;
      this.settingsTab = "general";
      this.history = [];
      this.item = task("");
      host.innerHTML = `
        <div class="dd-panel translator">
          <div class="dd-topbar" data-drag>
            <div class="dd-brand"><img src="brand-icon.png" alt=""><span>蛋蛋翻译</span></div>
            <div class="dd-actions">${toolbar.map(([action, icon, title]) =>
              `<button class="icon-btn" data-act="${action}" title="${title}" aria-label="${title}">${ICONS[icon]}</button>`).join("")}</div>
          </div>
          <div class="source-area">
            <textarea class="source-textarea" rows="2" placeholder="输入原文" aria-label="原文"></textarea>
            <div class="source-bar">
              <button class="dir-pill" data-act="flip" title="翻转方向 ⌘L"><span class="dir-dot"></span><span data-dir-label></span></button>
              <div class="source-right">
                <button class="micro-btn" data-act="merge">${ICONS.merge}合行</button>
                <button class="icon-btn" data-act="clear" title="清空" aria-label="清空">${ICONS.clear}</button>
              </div>
            </div>
          </div>
          <div class="action-bar">
            <div class="action-left">
              <button class="btn-primary" data-act="primary">翻译<span class="kbd">⌘↩</span></button>
              <button class="btn-secondary" data-act="ai">AI<span class="kbd">⌘⇧↩</span></button>
            </div>
            <div class="status-right" role="status"></div>
          </div>
          <div class="results-area">
            ${["mt", "ai"].map(k => `<div class="result-pane" data-pane="${k}">
              <div class="pane-head">
                <div class="pane-meta"><span class="pane-tag"></span><span class="provider"></span><span class="outdated">待更新</span></div>
                <button class="copy-btn" data-act="copy-${k === 'mt' ? 'primary' : 'ai'}" title="${k === 'mt' ? '⌘⇧C' : '⌘⌥C'}">复制</button>
              </div>
              <div class="pane-body"></div>
            </div>`).join("")}
          </div>
          <div class="dd-footer"><button class="footer-btn mono" data-act="open-hotkeys"></button><button class="footer-btn" data-act="quit">退出</button></div>
        </div><div class="settings-host" hidden></div>`;
      this.editor = this.find("textarea");
      this.translator = this.find(".translator");
      this.settings = this.find(".settings-host");
      this.bind();
    }

    find(selector) { return this.host.querySelector(selector); }
    button(action) { return this.find(`[data-act="${action}"]`); }
    current(k) { return this.item[k]?.id === this.item.id; }

    cancel() {
      clearTimeout(this.pending?.timer);
      this.pending = null;
      this.message = "";
      this.recovery = null;
    }

    after(kind, delay, finish) {
      const request = { kind, item: this.item };
      this.pending = request;
      request.timer = setTimeout(() => {
        if (request !== this.pending || request.item !== this.item) return;
        this.pending = null;
        finish();
        this.render();
      }, delay);
    }

    load(item, selection = [0, 0]) {
      this.cancel();
      this.item = item;
      this.editor.value = item.source;
      this.editor.setSelectionRange(...selection);
      this.editor.scrollTop = 0;
      this.render();
    }

    applyScene(key) {
      this.cancel();
      this.host.hidden = false;
      if (key.startsWith("settings-")) return this.showSettings(key.slice(9));
      this.showSettings(null);
      this.draft = null;
      const item = sample(SCENES[key]);
      this.history = ["gave", "cache"].map(source => sample({ source, mt: MOCK_ECDICT[source] }));
      this.load(item);
      if (item.mt) this.commit();
      this.render();
    }

    commit() {
      const item = { ...this.item };
      for (const k of ["mt", "ai"]) if (!this.current(k)) delete item[k];
      const index = this.history.findIndex(h => h.id === item.id);
      if (index >= 0) this.history[index] = item;
      else {
        this.history.push(item);
        if (this.history.length > 10) this.history.shift();
      }
    }

    position() {
      const i = this.history.findIndex(h => h.id === this.item.id);
      return i < 0 ? this.history.length : i;
    }

    step(delta) {
      const i = this.position();
      const next = i + delta;
      if (next < 0 || next >= this.history.length + Number(!!this.draft)) return;
      if (i === this.history.length) {
        this.draft = { item: this.item, selection: [this.editor.selectionStart, this.editor.selectionEnd] };
      }
      if (next === this.history.length) {
        const draft = this.draft;
        this.draft = null;
        this.load(draft.item, draft.selection);
      } else this.load({ ...this.history[next] });
      this.editor.focus({ preventScroll: true });
    }

    edit() {
      const value = this.editor.value;
      this.cancel();
      this.draft = null;
      this.item = value ? { ...this.item, ...task(value) } : task("");
      if (!this.composing && prefs.instantDict && isCandidate(value)) {
        this.after("local", 180, () => this.lookup(false));
      }
      this.render();
    }

    lookup(submitted) {
      if (scenario.value === "dict") {
        this.message = "词库不可用";
        this.recovery = ["machine", "继续机翻"];
        return true;
      }
      const key = this.item.source.trim().toLowerCase().replaceAll("’", "'");
      if (!Object.hasOwn(MOCK_ECDICT, key)) return false;
      this.item.mt = { id: this.item.id, value: MOCK_ECDICT[key] };
      if (submitted) this.commit();
      return true;
    }

    run(kind, machineOnly = false) {
      const { source, target, id } = this.item;
      if (!source.trim() || this.composing || this.pending?.kind === kind) return;
      this.cancel();
      if (kind === "mt" && !machineOnly && target === "zh" && isCandidate(source) && this.lookup(true)) {
        this.render();
        return;
      }
      if (!prefs[kind]) {
        this.message = kind === "mt" ? "机翻未配置" : "AI 未配置";
        this.recovery = ["services", "去配置"];
      } else {
        this.after(kind, kind === "ai" ? 420 : 300, () => {
          if (scenario.value === "failure") {
            this.message = "请求失败，请手动重试";
            return;
          }
          this.item[kind] = { id, value: mockTranslate(source, target)[kind] };
          this.commit();
        });
      }
      this.render();
    }

    renderPane(k) {
      const pane = this.find(`[data-pane="${k}"]`);
      const result = this.item[k];
      const ai = k === "ai";
      const stale = !!result && !this.current(k);
      const loading = this.pending?.kind === k;
      const visible = !ai || !!result || loading;
      pane.classList.toggle("collapsed", !visible);
      pane.inert = !visible;
      pane.classList.toggle("is-stale", stale);
      pane.querySelector(".outdated").hidden = !stale;
      const copy = pane.querySelector("button");
      copy.disabled = !result || stale;
      // 另一栏变化、复制反馈和键入都不能打断这栏的阅读位置。
      const content = result || (loading ? "loading" : "empty");
      if (pane.contentKey === content) return;
      pane.contentKey = content;
      clearTimeout(copy.feedback);
      copy.textContent = "复制";
      copy.classList.remove("copied");
      const body = pane.querySelector(".pane-body");
      const previousHeight = body.offsetHeight;
      const value = result?.value;
      const dict = typeof value === "object";
      pane.classList.toggle("is-empty", !result);
      pane.classList.toggle("is-dict", dict);
      pane.classList.toggle("is-mt", !dict && !ai);
      pane.classList.toggle("is-ai", ai);
      pane.querySelector(".pane-head").hidden = !result;
      pane.querySelector(".pane-tag").textContent = dict ? "离线" : ai ? "AI" : "机翻";
      pane.querySelector(".provider").textContent = "· " + (dict ? "ECDICT" : ai ? "Qwen-MT-Flash" : "阿里云");
      if (dict) {
        body.innerHTML = `<div class="dict-head"><span class="dict-word">${esc(value.word)}</span><span class="dict-phonetic">/${esc(value.phonetic)}/</span></div>
          <div class="translation">${esc(value.translation)}</div>${value.lemma ? `<div class="dict-lemma">${esc(value.lemma)}</div>` : ""}`;
      } else if (result) body.innerHTML = `<div class="translation">${esc(value)}</div>`;
      else body.innerHTML = `<div class="empty-hint">${loading ? "翻译中…" : "⌘↩ 翻译"}</div>`;
      body.scrollTop = 0;
      if (previousHeight && visible && !matchMedia("(prefers-reduced-motion: reduce)").matches) {
        body.getAnimations().forEach(animation => animation.cancel());
        const height = body.offsetHeight;
        if (height !== previousHeight) body.animate([{height: `${previousHeight}px`}, {height: `${height}px`}], {duration: 180, easing: "ease-out"});
      }
    }

    render() {
      const { source, target, locked } = this.item;
      this.translator.classList.toggle("is-dark", this.dark);
      this.button("pin").classList.toggle("is-active", this.pinned);
      this.button("pin").setAttribute("aria-pressed", this.pinned);
      this.button("ocr").title = `截图 ${prefs.hotkeys.ocr}`;
      this.button("open-hotkeys").textContent = prefs.hotkeys.toggle;
      const i = this.position();
      this.button("hist-prev").disabled = i === 0;
      this.button("hist-next").disabled = i + 1 >= this.history.length + Number(!!this.draft);
      this.button("flip").classList.toggle("locked", !!locked);
      this.find("[data-dir-label]").textContent = target === "en" ? "中 → 英" : "英 → 中";
      this.button("merge").hidden = !source.includes("\n");
      this.button("clear").hidden = !source;
      for (const a of ["primary", "ai", "flip"]) this.button(a).disabled = !source.trim();
      const busy = this.pending?.kind;
      const status = this.find(".status-right");
      if (busy === "ai" || busy === "mt") {
        status.innerHTML = `${busy === "ai" ? "AI " : ""}翻译中… <button class="micro-btn" data-act="cancel">取消</button>`;
      } else {
        status.textContent = this.message || (this.item.mt && !this.current("mt") ? "按 ⌘↩ 更新" : "");
        if (this.recovery) status.insertAdjacentHTML("beforeend", `<button class="micro-btn" data-act="${this.recovery[0]}">${this.recovery[1]}</button>`);
      }
      this.renderPane("mt");
      this.renderPane("ai");
      if (!this.settings.hidden) this.refreshSettings();
      this.fitEditor();
    }

    fitEditor() {
      const ta = this.editor;
      if (!ta.clientWidth) return;
      const scroll = ta.scrollTop;
      ta.style.height = "auto";
      ta.style.height = `${ta.scrollHeight}px`;
      ta.scrollTop = scroll;
    }

    refreshSettings() {
      const root = this.settings;
      if (!root.querySelector(`[data-tab="${this.settingsTab}"].active`)) {
        root.innerHTML = this.htmlSettings();
      }
      root.firstElementChild.classList.toggle("is-dark", this.dark);
      for (const input of root.querySelectorAll("[data-pref]")) input.checked = prefs[input.dataset.pref];
      for (const button of root.querySelectorAll("[data-perm]")) {
        const enabled = prefs[button.dataset.perm];
        button.classList.toggle("granted", enabled);
        button.textContent = enabled ? "已授权" : "去开启";
      }
      for (const group of root.querySelectorAll("[data-service]")) {
        const configured = prefs[group.dataset.service];
        const status = group.querySelector(".s-group-head span:last-child");
        status.textContent = configured ? "已配置" : "未配置";
        status.className = configured ? "configured" : "warning";
        group.querySelector(".remove").hidden = !configured;
      }
      if (this.settingsTab !== "hotkeys") return;
      const warning = root.querySelector(".warning");
      warning.hidden = !this.conflict;
      warning.textContent = this.conflict;
      for (const button of root.querySelectorAll("[data-hk]")) {
        const key = button.dataset.hk;
        const recording = this.recordingKey === key;
        button.classList.toggle("recording", recording);
        button.textContent = recording ? "请按键" : prefs.hotkeys[key];
      }
      const chips = root.querySelector(".chips");
      const signature = JSON.stringify(prefs.blacklist);
      if (chips.dataset.items === signature) return;
      chips.dataset.items = signature;
      chips.innerHTML = prefs.blacklist.map(a => `<span class="chip">${esc(a)}<button data-rm-bl="${esc(a)}" aria-label="移除 ${esc(a)}">×</button></span>`).join("");
      root.querySelector("[data-add-app]").innerHTML = '<option value="">添加应用</option>' +
        apps.filter(a => !prefs.blacklist.includes(a)).map(a => `<option>${esc(a)}</option>`).join("");
    }

    htmlSettings() {
      const t = this.settingsTab;
      const toggle = (pref, label, hint = "") => `
        <div class="s-row">
          <div><label for="${this.host.id}-${pref}">${label}</label>${hint ? `<div class="s-sub">${hint}</div>` : ""}</div>
          <label class="switch"><input id="${this.host.id}-${pref}" type="checkbox" data-pref="${pref}"><span class="switch-track"></span></label>
        </div>`;
      let content = "";
      if (t === "general") {
        content = `
          <div class="s-group">
            ${toggle("launchAtLogin", "登录时启动")}
            ${toggle("pinOnDrag", "拖拽后置顶")}
            ${toggle("instantDict", "英文短词即时查词", "仅查本地词库")}
          </div>
          <div class="s-group">
            <div class="s-group-head"><span>权限</span></div>
            <div class="s-row">
              <div><div>辅助功能</div><div class="s-sub">划词</div></div>
              <button class="perm-btn" data-perm="accessibilityGranted"></button>
            </div>
            <div class="s-row">
              <div><div>屏幕录制</div><div class="s-sub">截图 OCR</div></div>
              <button class="perm-btn" data-perm="screenRecordingGranted"></button>
            </div>
          </div>`;
      } else if (t === "hotkeys") {
        content = `
          <div class="s-group">
            <div class="s-group-head">
              <span>全局快捷键</span>
              <button class="footer-btn" data-act="reset-hk">恢复默认</button>
              <span class="warning" role="alert" hidden></span>
            </div>
            <div class="s-row"><span>唤起窗口</span><button class="hk-btn" data-hk="toggle"></button></div>
            <div class="s-row"><span>划词翻译</span><button class="hk-btn" data-hk="selection"></button></div>
            <div class="s-row"><span>截图翻译</span><button class="hk-btn" data-hk="ocr"></button></div>
          </div>
          <div class="s-group">
            ${toggle("floatingOrbEnabled", "鼠标划词浮标")}
            <div class="s-row"><span class="s-sub">排除应用</span>
              <select data-add-app aria-label="添加排除应用"></select>
            </div>
            <div class="chips"></div>
          </div>`;
      } else {
        content = ["mt", "ai"].map(k => `<div class="s-group" data-service="${k}">
          <div class="s-group-head"><span>${k === "mt" ? "阿里云机翻" : "Qwen-MT-Flash"}</span>
            <span></span></div>
          ${(k === "mt" ? ["AccessKey ID", "AccessKey Secret"] : ["API Key（北京）"]).map(name =>
            `<input class="s-input" type="password" autocomplete="new-password" placeholder="${name}" aria-label="${name}">`).join("")}
          <div class="s-row">
            <button class="btn-primary" data-act="save-cred">保存</button>
            <span class="s-sub" role="status"></span>
            <button class="footer-btn remove" data-act="remove-cred">移除</button>
          </div>
        </div>`).join("") + `<div class="s-note">仅存本机钥匙串，AI 需手动触发。此处只模拟配置，不保存输入。</div>`;
      }

      return `
        <div class="dd-panel ${this.dark ? "is-dark" : ""} settings-view">
          <div class="settings-head">
            <button class="back-btn" data-act="back">‹ 返回</button>
            <div class="dd-brand"><img src="brand-icon.png" alt="" /><span>蛋蛋翻译</span></div>
          </div>
          <div class="settings-tabs">
            <button class="s-tab ${t === "general" ? "active" : ""}" data-tab="general">常规</button>
            <button class="s-tab ${t === "hotkeys" ? "active" : ""}" data-tab="hotkeys">快捷键</button>
            <button class="s-tab ${t === "services" ? "active" : ""}" data-tab="services">服务</button>
          </div>
          <div class="settings-body">${content}</div>
        </div>`;
    }

    showSettings(tab) {
      this.recordingKey = null;
      this.conflict = "";
      this.translator.hidden = !!tab;
      this.settings.hidden = !tab;
      if (tab) {
        this.settingsTab = tab;
        this.cancel();
      } else this.settings.replaceChildren();
      this.render();
    }

    record(event) {
      const combo = shortcut(event);
      if (event.key === "Escape") this.recordingKey = null;
      else if (!combo) return;
      else if (Object.keys(defaults).some(k => k !== this.recordingKey && prefs.hotkeys[k] === combo)) {
        this.conflict = "快捷键冲突，保留原键";
      } else {
        prefs.hotkeys[this.recordingKey] = combo;
        this.conflict = "";
      }
      this.recordingKey = null;
      syncAll();
    }

    bind() {
      const ta = this.editor;
      ta.addEventListener("compositionstart", () => { this.composing = true; this.cancel(); this.render(); });
      ta.addEventListener("compositionend", () => { this.composing = false; this.edit(); });
      ta.addEventListener("input", () => this.edit());
      this.host.addEventListener("focusin", () => { active = this; });
      this.host.addEventListener("change", ({target}) => {
        if (target.dataset.pref) {
          prefs[target.dataset.pref] = target.checked;
          if (!prefs.instantDict) for (const panel of panels) if (panel.pending?.kind === "local") panel.cancel();
        } else if (target.hasAttribute("data-add-app") && target.value) prefs.blacklist.push(target.value);
        else return;
        syncAll();
      });
      this.host.addEventListener("click", event => {
        const el = event.target.closest("button");
        if (!el) return;
        active = this;
        const {act, tab, perm, rmBl, hk} = el.dataset;
        if (hk) {
          this.recordingKey = this.recordingKey === hk ? null : hk;
          this.conflict = "";
          this.render();
          return;
        }
        if (tab) return this.showSettings(tab);
        if (perm) prefs[perm] = !prefs[perm];
        else if (rmBl) prefs.blacklist = prefs.blacklist.filter(app => app !== rmBl);
        else if (act === "reset-hk") {
          prefs.hotkeys = { ...defaults };
          this.conflict = "";
        } else if (act === "save-cred" || act === "remove-cred") {
          const group = el.closest("[data-service]");
          const fields = [...group.querySelectorAll("input")];
          const save = act === "save-cred";
          if (save && fields.some(field => !field.value.trim())) {
            group.querySelector("[role=status]").textContent = "请填完整";
            return;
          }
          if (!save && el.textContent === "移除") {
            el.textContent = "确认移除";
            el.insertAdjacentHTML("beforebegin", '<button class="footer-btn" data-act="keep-cred">取消</button>');
            return;
          }
          const k = group.dataset.service;
          prefs[k] = save;
          for (const panel of panels) {
            const section = panel.find(`[data-service="${k}"]`);
            if (!section) continue;
            panel.refreshSettings();
            section.querySelector("[role=status]").textContent = save ? "模拟已保存" : "已移除";
            section.querySelector(".remove").textContent = "移除";
            section.querySelector('[data-act="keep-cred"]')?.remove();
          }
          fields.forEach(field => { field.value = ""; });
          return;
        } else if (act === "keep-cred") {
          el.nextElementSibling.textContent = "移除";
          el.remove();
          return;
        } else return this.action(act);
        syncAll();
      });
    }

    action(a) {
      if (this.composing) return;
      switch (a) {
        case "settings": return this.showSettings(this.settingsTab);
        case "services": return this.showSettings("services");
        case "permissions": return this.showSettings("general");
        case "open-hotkeys": return this.showSettings("hotkeys");
        case "back": this.showSettings(null); break;
        case "pin": this.pinned = !this.pinned; this.render(); break;
        case "primary": this.run("mt"); break;
        case "machine": this.run("mt", true); break;
        case "ai": this.run("ai"); break;
        case "cancel": this.cancel(); this.render(); break;
        case "hist-prev": return this.step(-1);
        case "hist-next": return this.step(1);
        case "flip": {
          if (!this.item.source.trim()) return;
          this.cancel();
          const target = this.item.target === "en" ? "zh" : "en";
          this.item = { ...this.item, ...task(this.item.source, target) };
          this.draft = null;
          this.run("mt");
          break;
        }
        case "merge": {
          const merged = mergeLines(this.item.source);
          this.editor.focus();
          this.editor.select();
          // 浏览器原生编辑事务保留撤销栈；不支持 insertText 时直接替换。
          if (!document.execCommand("insertText", false, merged)) {
            this.editor.value = merged;
            this.edit();
          }
          break;
        }
        case "clear": this.draft = null; this.load(task("")); break;
        case "copy-primary": return this.copy("mt");
        case "copy-ai": return this.copy("ai");
        case "ocr": switchMode("sandbox"); return startOcr();
        case "quit":
          this.history = [];
          this.draft = null;
          this.load(task(""));
          this.host.hidden = true;
          return;
        default: return;
      }
      this.editor.focus({ preventScroll: true });
    }

    async copy(k) {
      if (!this.current(k)) return;
      const {value} = this.item[k];
      const text = typeof value === "string" ? value : [value.word, value.translation, value.lemma].filter(Boolean).join("\n");
      const item = this.item;
      const button = this.button(k === "mt" ? "copy-primary" : "copy-ai");
      try {
        await navigator.clipboard.writeText(text);
      } catch {
        if (this.item === item) {
          button.textContent = "请手动复制";
          clearTimeout(button.feedback);
          button.feedback = setTimeout(() => { button.textContent = "复制"; }, 1500);
        }
        return;
      }
      if (this.item !== item) return;
      clearTimeout(button.feedback);
      button.textContent = "已复制";
      button.classList.add("copied");
      button.feedback = setTimeout(() => { button.textContent = "复制"; button.classList.remove("copied"); }, 1500);
    }
  }

  const apps = [...prefs.blacklist, "Safari", "Chrome", "Firefox", "备忘录"];
  const light = new Panel(byId("host-light"));
  const dark = new Panel(byId("host-dark"), true);
  const sbWrap = byId("sandbox-panel-wrap");
  const sb = new Panel(sbWrap);
  const panels = [light, dark, sb];
  let active = light;
  light.applyScene("word");
  dark.applyScene("word");
  sb.load(task(""));

  function shortcut(e) {
    if (!(e.altKey || e.ctrlKey || e.metaKey)) return null;
    const key = e.code.replace(/^(Key|Digit)/, "");
    if (!/^(?:[A-Z0-9]|F(?:[1-9]|1\d|20)|Space|Arrow(?:Up|Down|Left|Right))$/.test(key)) return null;
    const label = {Space: "空格", ArrowLeft: "←", ArrowRight: "→", ArrowUp: "↑", ArrowDown: "↓"}[key] || key;
    return `${e.ctrlKey ? "⌃" : ""}${e.altKey ? "⌥" : ""}${e.shiftKey ? "⇧" : ""}${e.metaKey ? "⌘" : ""}${label}`;
  }

  const desktop = byId("mock-desktop");
  const sandbox = byId("sandbox-stage");
  const orb = byId("selection-orb");
  const overlay = byId("ocr-overlay");
  const rect = byId("ocr-rect");
  const toggle = byId("sb-float-toggle");
  const menu = byId("mb-egg");
  let anchor = { x: 0, y: 72 };
  let selectionEnd = null;
  let orbTimer, drag, capture;

  function syncAll() {
    hideOrb();
    toggle.checked = prefs.floatingOrbEnabled;
    for (const panel of panels) panel.render();
    for (const [k, key] of Object.entries(prefs.hotkeys)) byId(`sb-${k}`).querySelector("code").textContent = key;
    byId("mock-ide").querySelector(".win-bar span:last-child").textContent = prefs.blacklist.includes("Xcode")
      ? `Xcode（不弹浮标，可用 ${prefs.hotkeys.selection}）` : "Xcode（可划词）";
    byId("mock-ocr").querySelector(".win-bar span:last-child").textContent = `图片文字（截图 ${prefs.hotkeys.ocr}）`;
  }

  function switchMode(mode) {
    const preview = mode === "preview";
    if (!overlay.hidden) endOcr();
    hideOrb();
    for (const p of panels) {
      p.cancel();
      p.recordingKey = null;
    }
    document.querySelectorAll("[data-mode]").forEach(b => b.classList.toggle("active", b.dataset.mode === mode));
    byId("preview-stage").hidden = byId("scene-bar").hidden = !preview;
    sandbox.hidden = preview;
    active = preview ? light : sb;
    syncAll();
  }

  document.querySelectorAll("[data-mode]").forEach(b => b.onclick = () => switchMode(b.dataset.mode));
  document.querySelectorAll("[data-scene]").forEach(b => b.onclick = () => {
    document.querySelectorAll("[data-scene]").forEach(x => x.classList.toggle("active", b === x));
    for (const p of [light, dark]) p.applyScene(b.dataset.scene);
    active = light;
  });
  scenario.onchange = () => {
    if (!overlay.hidden) endOcr();
    for (const p of panels) p.cancel();
    prefs.mt = prefs.ai = scenario.value !== "service";
    prefs.accessibilityGranted = prefs.screenRecordingGranted = scenario.value !== "permission";
    syncAll();
  };

  // 记住首选锚点；结果变高时只让位，不把修正后的位置当成新的拖动位置。
  const clamp = (value, min, max) => Math.max(min, Math.min(value, max));
  function place() {
    if (sandbox.hidden || sbWrap.hidden) return;
    const w = sbWrap.offsetWidth, h = sbWrap.offsetHeight;
    sbWrap.style.left = `${clamp(anchor.x, 8, desktop.clientWidth - w - 8)}px`;
    sbWrap.style.top = `${clamp(anchor.y, 32, desktop.clientHeight - h - 8)}px`;
  }
  const resize = new ResizeObserver(place);
  resize.observe(sbWrap);
  resize.observe(desktop);

  function openAt(point, text = "", message = "", permission = false) {
    const keep = sb.pinned && !sbWrap.hidden;
    sbWrap.hidden = false;
    active = sb;
    sb.showSettings(null);
    if (text) {
      sb.draft = null;
      sb.load(task(text));
      sb.run("mt");
    } else if (message) {
      sb.cancel();
      sb.message = message;
      if (permission) sb.recovery = ["permissions", "去开启"];
      sb.render();
    }
    if (!keep) {
      anchor = point || { x: (desktop.clientWidth - sbWrap.offsetWidth) / 2, y: 72 };
      if (point?.near && anchor.x + sbWrap.offsetWidth > desktop.clientWidth - 8) {
        anchor = { x: anchor.x - sbWrap.offsetWidth - 24, y: anchor.y };
      }
    }
    place();
    sb.editor.focus({ preventScroll: true });
    if (!text && !message) sb.editor.select();
  }

  function closePanel() {
    sb.cancel();
    sb.recordingKey = null;
    sbWrap.hidden = true;
    sb.showSettings(null);
  }
  function togglePanel() {
    if (!sbWrap.hidden && !sb.pinned) closePanel();
    else openAt();
  }
  menu.onclick = () => sbWrap.hidden ? openAt({x: desktop.clientWidth - 436, y: 36}) : closePanel();
  byId("sb-toggle").onclick = togglePanel;
  byId("sb-theme").onclick = e => {
    sb.dark = !sb.dark;
    e.currentTarget.textContent = sb.dark ? "切换浅色浮窗" : "切换深色浮窗";
    sb.render();
  };
  toggle.onchange = () => { prefs.floatingOrbEnabled = toggle.checked; syncAll(); };

  function hideOrb() {
    clearTimeout(orbTimer);
    orb.hidden = true;
  }
  const pointAt = e => {
    const b = desktop.getBoundingClientRect();
    return { x: e.clientX - b.left, y: e.clientY - b.top };
  };
  const nearby = p => p && ({ x: p.x + 12, y: p.y + 12, near: true });
  function selection() {
    const s = window.getSelection();
    const from = s.anchorNode?.parentElement?.closest(".doc-body, .code-body");
    if (!from || !from.contains(s.focusNode) || s.isCollapsed) return null;
    const text = s.toString().trim();
    return text ? { text, app: from.matches(".code-body") ? "Xcode" : "Safari" } : null;
  }
  function translateSelection() {
    const selected = selection();
    hideOrb();
    if (!prefs.accessibilityGranted) return openAt(null, "", "需要辅助功能", true);
    if (!selected) return openAt(null, "", "未检测到选区");
    openAt(nearby(selectionEnd), selected.text);
  }
  for (const button of [orb, byId("sb-selection")]) {
    button.onmousedown = e => e.preventDefault();
    button.onclick = translateSelection;
  }
  let start;
  desktop.addEventListener("mousedown", e => {
    if (e.target.closest("#selection-orb, #mb-egg, #ocr-overlay")) return;
    hideOrb();
    if (sbWrap.contains(e.target)) {
      if (!e.target.closest("[data-drag]") || e.target.closest("button")) return;
      const r = sbWrap.getBoundingClientRect();
      drag = { dx: e.clientX - r.left, dy: e.clientY - r.top };
      e.preventDefault();
      return;
    }
    if (!sbWrap.hidden && !sb.pinned) closePanel();
    start = pointAt(e);
  });
  window.addEventListener("mousemove", e => {
    if (drag) {
      const p = pointAt(e);
      anchor = { x: p.x - drag.dx, y: p.y - drag.dy };
      drag.moved = true;
      place();
    } else if (!orb.hidden && Math.hypot(pointAt(e).x - selectionEnd.x, pointAt(e).y - selectionEnd.y) > 96) hideOrb();
  });
  window.addEventListener("mouseup", e => {
    if (drag) {
      if (drag.moved) {
        anchor = {x: sbWrap.offsetLeft, y: sbWrap.offsetTop};
        if (prefs.pinOnDrag && !sb.pinned) sb.action("pin");
      }
      drag = null;
      return;
    }
    if (!start) return;
    const p = pointAt(e);
    const distance = Math.hypot(start.x - p.x, start.y - p.y);
    start = null;
    const selected = selection();
    selectionEnd = selected ? p : null;
    if (!selected || !prefs.floatingOrbEnabled || !prefs.accessibilityGranted || prefs.blacklist.includes(selected.app)) return;
    if (distance < 8 && e.detail < 2) return;
    orb.style.left = `${clamp(p.x + 12, 8, desktop.clientWidth - 36)}px`;
    orb.style.top = `${clamp(p.y + 12, 32, desktop.clientHeight - 36)}px`;
    orb.hidden = false;
    orbTimer = setTimeout(hideOrb, 3500);
  });
  window.addEventListener("scroll", hideOrb, true);
  window.addEventListener("wheel", hideOrb, {passive: true});

  // 原型只识别与框选相交的样例文字行，空白区域不提供默认文本。
  function startOcr() {
    if (!overlay.hidden) return;
    hideOrb();
    if (!prefs.screenRecordingGranted) return openAt(null, "", "需要屏幕录制", true);
    sb.cancel();
    sb.render();
    capture = { hidden: sbWrap.hidden, focus: document.activeElement };
    if (!sb.pinned) sbWrap.hidden = true;
    overlay.hidden = false;
    rect.hidden = true;
  }
  function endOcr() {
    overlay.hidden = rect.hidden = true;
    sbWrap.hidden = capture.hidden;
    capture.focus?.focus({ preventScroll: true });
    capture = null;
    place();
  }
  byId("sb-ocr").onclick = startOcr;
  overlay.onpointerdown = e => {
    if (e.button !== 0) return;
    overlay.setPointerCapture(e.pointerId);
    capture.start = pointAt(e);
    rect.hidden = false;
    drawBox(e);
  };
  function drawBox(e) {
    if (!capture?.start) return;
    const p = pointAt(e), a = capture.start;
    rect.style.left = `${Math.min(a.x, p.x)}px`;
    rect.style.top = `${Math.min(a.y, p.y)}px`;
    rect.style.width = `${Math.abs(p.x - a.x)}px`;
    rect.style.height = `${Math.abs(p.y - a.y)}px`;
  }
  overlay.onpointermove = drawBox;
  overlay.onpointercancel = () => { if (capture) endOcr(); };
  overlay.onpointerup = e => {
    if (!capture?.start) return;
    drawBox(e);
    const box = rect.getBoundingClientRect();
    const point = nearby(pointAt(e));
    endOcr();
    if (box.width < 14 || box.height < 14) return;
    if (scenario.value === "capture") return openAt(point, "", "截图失败");
    const lines = [];
    const range = document.createRange();
    for (const line of document.querySelectorAll(".scan-body p")) {
      range.selectNodeContents(line);
      const r = range.getBoundingClientRect();
      if (box.left < r.right && box.right > r.left && box.top < r.bottom && box.bottom > r.top) lines.push(line.textContent);
    }
    const text = mergeLines(lines.join("\n"));
    openAt(point, text, text ? "" : "未识别到文字");
  };

  function stopRecording() {
    for (const panel of panels) {
      if (!panel.recordingKey) continue;
      const key = panel.recordingKey;
      panel.recordingKey = null;
      const button = panel.find(`[data-hk="${key}"]`);
      if (button) {
        button.textContent = prefs.hotkeys[key];
        button.classList.remove("recording");
      }
    }
  }
  document.addEventListener("pointerdown", e => {
    if (!e.target.closest(".recording")) stopRecording();
  }, true);
  window.addEventListener("blur", () => { stopRecording(); hideOrb(); drag = start = null; });
  window.addEventListener("keydown", e => {
    if (e.isComposing || e.keyCode === 229 || active.composing) return;
    hideOrb();
    if (!overlay.hidden) {
      if (e.key === "Escape") { e.preventDefault(); endOcr(); }
      return;
    }
    if (active.recordingKey) {
      e.preventDefault();
      active.record(e);
      return;
    }
    if (!sandbox.hidden && active.settings.hidden) {
      const key = shortcut(e);
      const entry = Object.keys(defaults).find(k => prefs.hotkeys[k] === key);
      if (entry) {
        e.preventDefault();
        if (!e.repeat) ({toggle: togglePanel, selection: translateSelection, ocr: startOcr})[entry]();
        return;
      }
    }
    if (active.host.hidden || e.target.closest?.("select")) return;
    if (e.key === "Escape") {
      e.preventDefault();
      if (!active.settings.hidden) active.action("back");
      else if (active.pending) active.action("cancel");
      else if (active === sb) closePanel();
      else active.editor.blur();
      return;
    }
    if (!active.settings.hidden || !(e.metaKey || e.ctrlKey)) return;
    const code = e.code;
    const action = code === "KeyC" && e.shiftKey && !e.altKey ? "copy-primary"
      : code === "KeyC" && e.altKey && !e.shiftKey ? "copy-ai"
      : code === "Enter" && e.shiftKey && !e.altKey ? "ai"
      : !e.altKey && !e.shiftKey && ({ Enter: "primary", KeyL: "flip", KeyP: "pin", BracketLeft: "hist-prev", BracketRight: "hist-next" })[code];
    if (!action) return;
    e.preventDefault();
    if (!e.repeat) active.action(action);
  });
})();

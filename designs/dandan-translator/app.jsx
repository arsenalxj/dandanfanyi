const { useState, useEffect, useRef } = React;

// ---------- 模拟数据 ----------

const MOCK_TRANSLATIONS = {
  "The meeting starts at nine.": "会议九点开始。",
  "会议九点开始。": "The meeting starts at nine.",
};

// 方向自动判定：含 CJK 字符 → 译为英文，否则 → 译为中文
function detectTarget(text) {
  return /[㐀-䶿一-鿿豈-﫿]/.test(text) ? "en" : "zh";
}
function directionLabel(target) {
  return target === "en" ? "中文 → 英文" : "英文 → 中文";
}

function mockTranslate(text, target) {
  const known = MOCK_TRANSLATIONS[text.trim()];
  if (known) return known;
  const hasCJK = /[一-鿿]/.test(text);
  if (target === "zh") return hasCJK ? text : `【模拟中文译文】${text}`;
  return hasCJK ? `[Mock English translation] ${text}` : text;
}

// ---------- 图标 ----------

function BubbleIcon({ size = 15 }) {
  return (
    <svg width={size} height={size} viewBox="0 0 16 16" fill="none">
      <path
        d="M2.5 3.5C2.5 2.95 2.95 2.5 3.5 2.5h9c.55 0 1 .45 1 1v6c0 .55-.45 1-1 1H6l-3.1 2.6c-.3.25-.9.02-.9-.4V3.5z"
        stroke="currentColor"
        strokeWidth="1.1"
        strokeLinejoin="round"
      />
      <path d="M5.2 6.2h5.6M5.2 8.4h3.4" stroke="currentColor" strokeWidth="1.1" strokeLinecap="round" />
    </svg>
  );
}

function GearIcon() {
  return (
    <svg width="14" height="14" viewBox="0 0 16 16" fill="none">
      <circle cx="8" cy="8" r="2.2" stroke="currentColor" strokeWidth="1.2" />
      <path
        d="M8 1.8v1.7M8 12.5v1.7M1.8 8h1.7M12.5 8h1.7M3.6 3.6l1.2 1.2M11.2 11.2l1.2 1.2M12.4 3.6l-1.2 1.2M4.8 11.2l-1.2 1.2"
        stroke="currentColor"
        strokeWidth="1.2"
        strokeLinecap="round"
      />
    </svg>
  );
}

function BackIcon() {
  return (
    <svg width="12" height="12" viewBox="0 0 12 12" fill="none">
      <path d="M7.5 2.5L4 6l3.5 3.5" stroke="currentColor" strokeWidth="1.4" strokeLinecap="round" strokeLinejoin="round" />
    </svg>
  );
}

// ---------- 单个译文区 ----------

function ResultSection({ source, result, error, placeholder, accessibilityId }) {
  return (
    <div className="result-section" data-accessibility-id={accessibilityId}>
      <span className="result-source">{source}</span>
      {error ? <div className="result-error">{error}</div> : null}
      {result ? (
        <div className="result-text">{result}</div>
      ) : !error ? (
        <span className="placeholder">{placeholder}</span>
      ) : null}
    </div>
  );
}

// ---------- 翻译页 ----------

function TranslatePage({ state, actions }) {
  const { sourceText, alibaba, qwen, status, busy } = state;
  const { setSourceText, runTranslate, openSettings, quitApp } = actions;

  const textareaRef = useRef(null);

  useEffect(() => {
    if (!busy && textareaRef.current) textareaRef.current.focus();
  }, [busy]);

  function onKeyDown(e) {
    if ((e.metaKey || e.ctrlKey) && e.key === "Enter") {
      e.preventDefault();
      runTranslate("alibaba");
    }
  }

  const hasInput = !!sourceText.trim();
  const direction = hasInput ? detectTarget(sourceText) : null;

  return (
    <div className="page" data-screen-label="翻译页">
      <div className="titlebar">
        <h1>蛋蛋翻译</h1>
        <div style={{ flex: 1 }}></div>
        <button
          className="icon-btn"
          aria-label="设置"
          data-accessibility-id="settings"
          disabled={busy}
          onClick={openSettings}
        >
          <GearIcon />
        </button>
      </div>

      <div className="source-box">
        <textarea
          ref={textareaRef}
          rows="3"
          placeholder="输入中文或英文，自动识别互译"
          data-accessibility-id="sourceText"
          value={sourceText}
          disabled={busy}
          onChange={(e) => setSourceText(e.target.value)}
          onKeyDown={onKeyDown}
        ></textarea>
      </div>

      <div className="actions-row">
        <button
          className="btn btn-primary"
          data-accessibility-id="alibabaTranslate"
          disabled={busy}
          onClick={() => runTranslate("alibaba")}
        >
          机器翻译<kbd>⌘↩</kbd>
        </button>
        <button
          className="btn btn-secondary"
          data-accessibility-id="qwenTranslate"
          title="Qwen-MT-Flash · 仅点击调用"
          disabled={busy}
          onClick={() => runTranslate("qwen")}
        >
          AI 翻译
        </button>
      </div>

      <div className={`status-label${status.kind === "error" ? " error" : ""}`}>
        {busy ? (
          <span><span className="spinner"></span>{status.text}</span>
        ) : status.text ? (
          status.text
        ) : direction ? (
          `自动识别：${directionLabel(direction)}`
        ) : (
          ""
        )}
      </div>

      <div className="results-stack">
        <ResultSection
          source="阿里云机器翻译"
          result={alibaba.text}
          error={alibaba.error}
          placeholder="机器翻译结果"
          accessibilityId="alibabaResult"
        />
        <ResultSection
          source="Qwen-MT-Flash"
          result={qwen.text}
          error={qwen.error}
          placeholder="AI 翻译结果 · 仅点击调用"
          accessibilityId="qwenResult"
        />
      </div>

      <div className="footer-row">
        <span className="hint"><kbd>⌃⌥⌘T</kbd> 打开窗口 · <kbd>⌘↩</kbd> 机器翻译</span>
        <div style={{ flex: 1 }}></div>
        <button className="btn btn-quit" data-accessibility-id="quit" disabled={busy} onClick={quitApp}>退出</button>
      </div>
    </div>
  );
}

// ---------- 设置页 ----------

function SettingsPage({ state, actions }) {
  const { creds, busy } = state;
  const { saveCreds, backToTranslate } = actions;
  const [draft, setDraft] = useState(creds);
  const [error, setError] = useState("");

  // 控制台切换“已配置/未配置”时，草稿跟随最新凭据
  useEffect(() => { setDraft(creds); }, [creds]);

  function update(key, value) {
    setDraft({ ...draft, [key]: value });
    setError("");
  }

  function onSave() {
    saveCreds(draft);
  }

  return (
    <div className="page settings-page" data-screen-label="设置页">
      <div className="titlebar">
        <button className="icon-btn" aria-label="返回" disabled={busy} onClick={backToTranslate}><BackIcon /></button>
        <h1 style={{ marginLeft: 4 }}>设置</h1>
      </div>

      <p className="settings-note">
        凭据保存在本机钥匙串。只有点击对应翻译按钮时，才会把原文发送给该服务；AI 翻译不会自动调用。
      </p>

      <div className="field-group">
        <label htmlFor="f-ak-id">阿里云 AccessKey ID</label>
        <input id="f-ak-id" type="password" autoComplete="off" value={draft.alibabaAccessKeyID}
          disabled={busy} onChange={(e) => update("alibabaAccessKeyID", e.target.value)}></input>
      </div>
      <div className="field-group">
        <label htmlFor="f-ak-secret">阿里云 AccessKey Secret</label>
        <input id="f-ak-secret" type="password" autoComplete="off" value={draft.alibabaAccessKeySecret}
          disabled={busy} onChange={(e) => update("alibabaAccessKeySecret", e.target.value)}></input>
      </div>
      <div className="field-group">
        <label htmlFor="f-qwen">百炼 API Key（北京）</label>
        <input id="f-qwen" type="password" autoComplete="off" value={draft.qwenAPIKey}
          disabled={busy} onChange={(e) => update("qwenAPIKey", e.target.value)}></input>
      </div>

      {error ? <div className="status-label error">{error}</div> : null}

      <div className="settings-actions">
        <button className="btn btn-secondary" disabled={busy} onClick={backToTranslate}>返回</button>
        <button className="btn btn-primary" disabled={busy} onClick={onSave}>保存</button>
      </div>
    </div>
  );
}

// ---------- 菜单栏 + 弹窗场景 ----------

function MenuBarScene({ state, actions }) {
  const { popoverOpen, page } = state;
  const { togglePopover } = actions;

  return (
    <div style={{ width: "100%" }}>
      <div className="menubar" data-screen-label="菜单栏">
        <span className="apple"></span>
        <span style={{ fontWeight: 600 }}>访达</span>
        <span>文件</span>
        <span>编辑</span>
        <span>显示</span>
        <span className="spacer"></span>
        <div className="status-icons">
          <button
            className={`dandan-icon-btn${popoverOpen ? " active" : ""}`}
            aria-label="蛋蛋翻译"
            title="蛋蛋翻译 · ⌃⌥⌘T"
            onClick={togglePopover}
          >
            <BubbleIcon />
          </button>
          <svg width="15" height="15" viewBox="0 0 16 16" fill="none">
            <path d="M2 5.5C4.2 3.4 6 2.5 8 2.5s3.8.9 6 3l-1.2 1.3C11 5 9.6 4.3 8 4.3S5 5 3.2 6.8L2 5.5z" fill="currentColor" />
            <path d="M4.5 8.2C5.7 7.1 6.8 6.5 8 6.5s2.3.6 3.5 1.7L10.3 9.5C9.5 8.7 8.8 8.3 8 8.3s-1.5.4-2.3 1.2L4.5 8.2z" fill="currentColor" />
            <circle cx="8" cy="11.6" r="1.3" fill="currentColor" />
          </svg>
          <span className="menubar-time">10月13日 周二 14:30</span>
        </div>
      </div>

      <div className="stage">
        <div className="popover-wrap">
          <div className={`popover-arrow${popoverOpen ? "" : " hidden-state"}`}></div>
          <div className={`popover${popoverOpen ? "" : " hidden-state"}`} data-screen-label="弹窗">
            {page === "settings" ? (
              <SettingsPage state={state} actions={actions} />
            ) : (
              <TranslatePage state={state} actions={actions} />
            )}
          </div>
        </div>
      </div>
    </div>
  );
}

// ---------- 控制台 ----------

function DevConsole({ state, actions }) {
  const [open, setOpen] = useState(true);
  const { networkMode, credsConfigured } = state;
  const { setNetworkMode, setCredsConfigured } = actions;

  if (!open) {
    return <button className="console-toggle" onClick={() => setOpen(true)}>原型控制台</button>;
  }

  return (
    <div className="console-panel">
      <h3>
        原型控制台
        <button className="btn" style={{ float: "right", color: "#86868b", background: "none", padding: 0, fontSize: 11 }} onClick={() => setOpen(false)}>隐藏</button>
      </h3>
      <div className="row">
        <div className="row-label">凭据状态</div>
        <div className="chip-row">
          <button className={`chip${credsConfigured ? " on" : ""}`} onClick={() => setCredsConfigured(true)}>已配置</button>
          <button className={`chip${!credsConfigured ? " on" : ""}`} onClick={() => setCredsConfigured(false)}>未配置</button>
        </div>
      </div>
      <div className="row">
        <div className="row-label">接口响应</div>
        <div className="chip-row">
          <button className={`chip${networkMode === "ok" ? " on" : ""}`} onClick={() => setNetworkMode("ok")}>成功</button>
          <button className={`chip${networkMode === "fail" ? " on" : ""}`} onClick={() => setNetworkMode("fail")}>失败</button>
        </div>
      </div>
    </div>
  );
}

// ---------- App ----------

const EMPTY_CREDS = { alibabaAccessKeyID: "", alibabaAccessKeySecret: "", qwenAPIKey: "" };
const DEMO_CREDS = { alibabaAccessKeyID: "LTAI••••••••", alibabaAccessKeySecret: "••••••••••", qwenAPIKey: "sk-••••••••" };

function App() {
  const [networkMode, setNetworkMode] = useState("ok");
  const [credsConfigured, setCredsConfigured] = useState(true);

  const [popoverOpen, setPopoverOpen] = useState(true);
  const [page, setPage] = useState("translate");
  const [sourceText, setSourceTextState] = useState("The meeting starts at nine.");
  // 两个服务各占独立结果位，互不覆盖
  const [alibaba, setAlibaba] = useState({ text: null, error: null });
  const [qwen, setQwen] = useState({ text: null, error: null });
  const [status, setStatus] = useState({ kind: "idle", text: "" });
  const [busy, setBusy] = useState(false);
  const [creds, setCreds] = useState(DEMO_CREDS);
  const [quitToast, setQuitToast] = useState(false);

  // 控制台开关直接写入演示/空凭据，不影响设置页保存的值
  function applyCredsPreset(configured) {
    setCredsConfigured(configured);
    setCreds(configured ? DEMO_CREDS : EMPTY_CREDS);
  }

  // 首次打开且凭据为空 → 直接进入设置页
  useEffect(() => {
    if (popoverOpen && !creds.alibabaAccessKeyID && !creds.alibabaAccessKeySecret && !creds.qwenAPIKey) {
      setPage("settings");
    }
  }, [popoverOpen]);

  // Esc 关闭弹窗
  useEffect(() => {
    function onKey(e) {
      if (e.key === "Escape" && popoverOpen) setPopoverOpen(false);
    }
    window.addEventListener("keydown", onKey);
    return () => window.removeEventListener("keydown", onKey);
  }, [popoverOpen]);

  function setSourceText(v) {
    setSourceTextState(v);
    if (!busy) {
      setAlibaba({ text: null, error: null });
      setQwen({ text: null, error: null });
      setStatus({ kind: "idle", text: "" });
    }
  }

  function runTranslate(service) {
    if (busy) return;
    const label = service === "alibaba" ? "阿里云机器翻译" : "Qwen-MT-Flash";
    const setSlot = service === "alibaba" ? setAlibaba : setQwen;

    if (!sourceText.trim()) {
      setStatus({ kind: "error", text: "请输入要翻译的文本" });
      return;
    }
    const hasCred = service === "alibaba"
      ? creds.alibabaAccessKeyID && creds.alibabaAccessKeySecret
      : !!creds.qwenAPIKey;
    if (!hasCred) {
      setStatus({ kind: "error", text: `缺少${service === "alibaba" ? "阿里云 AccessKey" : "百炼 API Key"}，请先在设置中配置` });
      return;
    }

    const target = detectTarget(sourceText);
    setBusy(true);
    setStatus({ kind: "busy", text: `${label}中…（${directionLabel(target)}）` });

    setTimeout(() => {
      setBusy(false);
      setStatus({ kind: "idle", text: "" });
      if (networkMode === "fail") {
        // 失败只更新自己区域的错误，保留该服务已有的成功译文
        setSlot((prev) => ({
          text: prev.text,
          error: service === "alibaba"
            ? "请求超时，请手动重试"
            : "服务返回错误，请稍后重试或检查 API Key",
        }));
        return;
      }
      setSlot({ text: mockTranslate(sourceText, target), error: null });
    }, service === "alibaba" ? 700 : 1200);
  }

  function openSettings() { setPage("settings"); }
  function backToTranslate() { setPage("translate"); }
  function saveCreds(draft) {
    setCreds(draft);
    setCredsConfigured(true);
    setPage("translate");
    setStatus({ kind: "idle", text: "凭据已保存到钥匙串" });
  }

  function quitApp() {
    setPopoverOpen(false);
    setQuitToast(true);
    setTimeout(() => setQuitToast(false), 2200);
  }

  const state = {
    networkMode, credsConfigured,
    popoverOpen, page, sourceText, alibaba, qwen, status, busy, creds,
  };
  const actions = {
    setNetworkMode, setCredsConfigured: applyCredsPreset,
    togglePopover: () => setPopoverOpen(!popoverOpen),
    setSourceText, runTranslate,
    openSettings, backToTranslate, saveCreds, quitApp,
  };

  return (
    <div style={{ width: "100%" }}>
      <MenuBarScene state={state} actions={actions} />
      <DevConsole state={state} actions={actions} />
      {quitToast ? (
        <div style={{
          position: "fixed", top: 44, left: "50%", transform: "translateX(-50%)",
          background: "rgba(28,28,30,0.92)", color: "#f5f5f7", fontSize: 12,
          padding: "8px 16px", borderRadius: 999, zIndex: 200,
        }}>
          App 已退出（原型中仅关闭弹窗演示）
        </div>
      ) : null}
    </div>
  );
}

ReactDOM.createRoot(document.getElementById("root")).render(<App />);

const { DesignCanvas, DCSection, DCArtboard } = window;
const { useState, useRef, useEffect, useLayoutEffect } = React;

function Settings({ configured, onSave, onClear, onBack }) {
  const [service, setService] = useState("machine");
  const [id, setId] = useState("");
  const [secret, setSecret] = useState("");
  const [message, setMessage] = useState("");
  function changeService(value) {
    setService(value); setId(""); setSecret(""); setMessage("");
  }
  function save(event) {
    event.preventDefault();
    if (!secret.trim() || (service === "machine" && !id.trim())) {
      setMessage("请填写完整的演示凭据。"); return;
    }
    onSave(service); setId(""); setSecret("");
    setMessage("已模拟保存，输入内容已清空。");
  }
  return <section className="settings-view">
    <header><button className="action subtle" onClick={onBack}>‹ 返回翻译</button><strong>服务设置</strong></header>
    <p className="demo-warning">原型演示，请勿输入真实密钥。只保存本页的“已配置”状态，刷新即清空，不写钥匙串。</p>
    <div className="service-tabs" role="group" aria-label="配置服务">
      <button aria-pressed={service === "machine"} onClick={() => changeService("machine")}>机器翻译</button>
      <button aria-pressed={service === "ai"} onClick={() => changeService("ai")}>AI 翻译</button>
    </div>
    <form onSubmit={save} autoComplete="off">
      <p className="service-state">{service === "machine" ? "阿里云 TranslateGeneral" : "百炼 Qwen-MT-Flash"} · {configured[service] ? "已配置（演示）" : "未配置"}</p>
      {service === "machine" && <label>AccessKey ID<input aria-label="AccessKey ID" type="password" value={id} onChange={e => setId(e.target.value)} autoComplete="off" /></label>}
      <label>{service === "machine" ? "AccessKey Secret" : "API Key"}<input aria-label={service === "machine" ? "AccessKey Secret" : "API Key"} type="password" value={secret} onChange={e => setSecret(e.target.value)} autoComplete="off" /></label>
      <div className="settings-actions"><button className="action primary" type="submit">模拟保存</button><button className="action" type="button" disabled={!configured[service]} onClick={() => { onClear(service); setId(""); setSecret(""); setMessage("已移除该服务的演示配置。"); }}>移除配置</button></div>
      <p role="status" className="settings-message">{message}</p>
    </form>
  </section>;
}

function TranslationPanel({ variant, label }) {
  const [source, setSource] = useState("temporary");
  const [primary, setPrimary] = useState(window.DandanSamples.temporary);
  const [ai, setAI] = useState(null);
  const [error, setError] = useState(null);
  const [busy, setBusy] = useState(null);
  const [settings, setSettings] = useState(false);
  const [closed, setClosed] = useState(false);
  const [configured, setConfigured] = useState({ machine: true, ai: true });
  const [copied, setCopied] = useState(null);
  const editor = useRef(null);
  const timer = useRef(null);
  const copyVersion = useRef(0);
  const [focusRequest, setFocusRequest] = useState(null);
  useLayoutEffect(() => {
    if (!focusRequest) return;
    editor.current?.focus({ preventScroll: true });
    if (focusRequest.select) editor.current?.select();
  }, [focusRequest]);
  useEffect(() => () => clearTimeout(timer.current), []);
  function focus(select = false) {
    setFocusRequest({ select });
  }
  function update(value) {
    copyVersion.current++; setCopied(null); setSource(value); setPrimary(null); setAI(null); setError(null);
  }
  function cancel() {
    clearTimeout(timer.current); setBusy(null); focus();
  }
  function translate(service) {
    if (busy || !source.trim()) return;
    const sample = window.DandanSamples[source.trim()];
    const local = service === "machine" && sample?.kind.startsWith("词典");
    if (!local && !configured[service]) {
      setError({ service, text: `尚未配置${service === "machine" ? "机器翻译" : "AI 翻译"}，请先打开设置。` });
      focus(); return;
    }
    setError(null); setBusy(service);
    timer.current = setTimeout(() => {
      setBusy(null);
      if (!sample) setError({ service, text: "此原文不在演示样例中。原型未连接真实服务，请从样例菜单选择。" });
      else if (service === "ai") setAI(sample.ai);
      else setPrimary(sample);
      if (editor.current?.closest("[data-variant]").contains(document.activeElement)) focus();
    }, 550);
  }
  async function copy(text, area) {
    const version = ++copyVersion.current;
    try {
      await navigator.clipboard.writeText(text);
      if (version === copyVersion.current) setCopied(area);
    } catch {
      if (version === copyVersion.current) setCopied("failed");
    }
  }
  function key(event) {
    event.stopPropagation();
    if (event.nativeEvent.isComposing || event.keyCode === 229) return;
    if (event.key === "Escape") {
      event.preventDefault(); event.stopPropagation();
      if (busy) cancel();
      else if (settings) { setSettings(false); focus(true); }
      else setClosed(true);
    } else if (event.key === "Enter" && (event.metaKey || event.ctrlKey) && !settings) {
      event.preventDefault(); event.stopPropagation(); translate("machine");
    }
  }
  const result = (title, text, area) => <section className="result" aria-label={area === "ai" ? "AI 结果" : "翻译结果"}>
    <div className="result-head"><span className={`chip ${title.startsWith("词典") ? "green" : "primary"}`}>{title.startsWith("词典") ? "离线" : area === "ai" ? "AI" : "机翻"}</span><span className="result-title">{title}</span><button className="action subtle copy" onClick={() => copy(text, area)}>{copied === area ? "已复制" : "复制"}</button></div>
    <div className="result-body">{text}</div>
  </section>;
  if (closed) return <div className={`panel interactive ${variant}`} data-variant={variant}><div className="closed-state"><img src="egg-icon.png" alt="蛋蛋翻译" /><strong>弹窗已收起</strong><p>原文和结果仍保留在本页。</p><button className="action primary" onClick={() => { setClosed(false); focus(true); }}>重新打开</button></div></div>;
  return <div className={`panel interactive ${variant}`} data-variant={variant} data-screen-label={label} onKeyDown={key} onWheelCapture={event => { if (!event.ctrlKey && !event.metaKey) event.stopPropagation(); }}>
    {variant === "glass-panel" && <div className="glass-bg" />}
    <header className="app-header"><div className="app-brand">{variant === "glass-panel" && <img src="egg-icon.png" alt="" />}<strong>{variant === "mission" ? "Dandan" : "蛋蛋翻译"}</strong></div><button aria-label="收起弹窗" className="action subtle" onClick={() => { cancel(); setClosed(true); }}>收起</button></header>
    {settings ? <Settings configured={configured} onSave={service => setConfigured(v => ({ ...v, [service]: true }))} onClear={service => setConfigured(v => ({ ...v, [service]: false }))} onBack={() => { setSettings(false); focus(true); }} /> : <>
      <div className="source-wrap"><textarea ref={editor} aria-label="翻译原文" placeholder="输入单词或句子" value={source} disabled={!!busy} onChange={e => update(e.target.value)} spellCheck="false" /></div>
      <div className="panel-toolbar"><div className="button-row"><button className="action primary translate" disabled={!!busy || !source.trim()} onClick={() => translate("machine")}>翻译 <span>⌘↩</span></button><button className="action" disabled={!!busy || !source.trim()} onClick={() => translate("ai")}>AI 翻译</button></div><button className="action subtle" disabled={!!busy} onClick={() => { setSettings(true); setError(null); }}>设置</button></div>
      <div className="status" role="status">{busy ? <><span>{busy === "ai" ? "AI 翻译演示中…" : "查询演示中…"}</span><button className="action subtle" onClick={cancel}>取消</button></> : <span>{/\p{Script=Han}/u.test(source) ? "中文 → 英文" : "外文 → 中文"}{primary?.kind.startsWith("词典") ? " · 离线词典样例" : " · 输入不自动翻译"}</span>}</div>
      <div className={variant === "glass-panel" ? "glass-sheet results-scroll" : "result-area results-scroll"}>
        {primary ? result(primary.kind, primary.text, "primary") : <div className="empty-result"><strong>译文会显示在这里</strong><p>英文单词先查词典，未收录再机翻。</p><p>AI 仅在点击后运行。</p></div>}
        {ai && result("AI 翻译 · Qwen-MT-Flash", ai, "ai")}
        {error && <div className="error-message" role="alert">{error.text}</div>}
        {copied === "failed" && <div className="error-message" role="alert">浏览器不允许复制，请选中译文手动复制。</div>}
      </div>
      <footer className="footer"><span>演示样例 · 未连接真实接口</span><span>Enter 换行</span></footer>
    </>}
    {!settings && <div className="sample-bar"><label>试一试<select aria-label="演示样例" disabled={!!busy} value="" onChange={e => { update(e.target.value); focus(true); }}><option value="" disabled>选择原文</option>{Object.keys(window.DandanSamples).map((value, i) => <option key={value} value={value}>{["单词 · temporary", "多义词 · bank", "英文句子", "中文句子", "多行文本"][i]}</option>)}<option value="unknown sample">未收录的演示原文</option></select></label></div>}
  </div>;
}

function App() {
  return <DesignCanvas><DCSection id="interactive-directions" title="蛋蛋翻译 · 三方向交互原型" subtitle="独立菜单栏工具 / 420 × 480 / 同一套交互，三种视觉表达">
    <DCArtboard id="interactive-a" label="A · 原生速查" width={420} height={480} x={0} y={0}><TranslationPanel variant="chrome" label="A · 原生速查" /></DCArtboard>
    <DCArtboard id="interactive-b" label="B · 玻璃工作台" width={420} height={480} x={460} y={0}><TranslationPanel variant="glass-panel" label="B · 玻璃工作台" /></DCArtboard>
    <DCArtboard id="interactive-c" label="C · 速查命令台" width={420} height={480} x={920} y={0}><TranslationPanel variant="mission" label="C · 速查命令台" /></DCArtboard>
  </DCSection></DesignCanvas>;
}
ReactDOM.createRoot(document.getElementById("root")).render(<App />);

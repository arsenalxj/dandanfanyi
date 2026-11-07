const { DesignCanvas, DCSection, DCArtboard, DCPostIt } = window;

const word = "temporary";
const definition = {
  heading: "temporary /ˈtempərəri/",
  lines: ["a. 暂时的，临时的", "n. 临时工，临时雇员", "[计] 临时"],
};
const machine = "这是一个临时文件。";
const ai = "This is a temporary file.";

function MacChrome() {
  return (
    <div className="panel-top" style={{ height: 27, display: "flex", alignItems: "center", justifyContent: "space-between", padding: "0 12px", fontSize: 11, fontWeight: 600, color: "rgba(29,29,31,.52)" }}>
      <span>蛋蛋翻译</span>
      <span style={{ color: "rgba(29,29,31,.35)" }}>—</span>
    </div>
  );
}

function NativeResult({ title, badge, children, tall }) {
  return (
    <div className="result" style={tall ? { paddingTop: 10 } : null}>
      <div className="result-head">
        <span className={`chip ${badge === "离线" ? "green" : "primary"}`}>{badge}</span>
        <span className="result-title">{title}</span>
      </div>
      <div className="result-body">{children}</div>
    </div>
  );
}

function NativePanel() {
  return (
    <div className="panel chrome" data-screen-label="A · 原生速查">
      <MacChrome />
      <div className="panel-input"><strong>{word}</strong></div>
      <div className="panel-toolbar">
        <div className="button-row">
          <button className="action primary">翻译 ⌘↩</button>
          <button className="action">AI 翻译</button>
        </div>
        <div className="chip-row"><button className="action subtle">设置</button></div>
      </div>
      <div className="status">英文 → 中文 · 已命中离线词库</div>
      <div className="result-area">
        <div className="result-separator"></div>
        <NativeResult title="词典释义 · ECDICT" badge="离线">
          <div style={{ fontWeight: 650, marginBottom: 3 }}>{definition.heading}</div>
          {definition.lines.map((line) => <div key={line}>{line}</div>)}
          <div className="meta" style={{ marginTop: 6 }}>未收录时自动使用机器翻译</div>
        </NativeResult>
        <div className="result-separator" style={{ marginTop: 5 }}></div>
        <NativeResult title="AI 翻译 · Qwen-MT-Flash" badge="点击">
          <em>{ai}</em>
        </NativeResult>
      </div>
      <div className="footer"><span className="kbd">⌃⌥⌘T 打开</span><button className="action subtle">退出</button></div>
    </div>
  );
}

function GlassPanel() {
  return (
    <div className="panel glass-panel" data-screen-label="B · 玻璃工作台">
      <div className="glass-bg"></div>
      <div className="glass-top"><span>●</span></div>
      <div className="glass-toolbar">
        <div className="glass-brand"><img src="egg-icon.png" alt="" /><span className="glass-brand-name">蛋蛋翻译</span></div>
        <div className="chip-row"><button className="action subtle">设置</button></div>
      </div>
      <div className="glass-input"><strong style={{ color: "#0068d9" }}>{word}</strong></div>
      <div className="floating-actions">
        <div className="round-action side">AI</div>
        <div className="round-action main">↩</div>
      </div>
      <div className="glass-sheet">
        <div className="result" style={{ paddingTop: 13 }}>
          <div className="result-head">
            <span className="chip green">离线</span>
            <span className="result-title">词典释义</span>
            <span className="chip">ECDICT</span>
          </div>
          <div className="result-body">
            <div style={{ fontSize: 15, fontWeight: 700, marginBottom: 3 }}>{definition.heading}</div>
            {definition.lines.map((line) => <div key={line}>{line}</div>)}
          </div>
        </div>
        <div style={{ margin: "4px 16px 8px", height: 1, background: "rgba(29,29,31,.08)" }}></div>
        <div className="result" style={{ paddingTop: 8 }}>
          <div className="result-head"><span className="chip primary">点击</span><span className="result-title">AI 翻译</span></div>
          <div className="result-body"><em>{ai}</em></div>
        </div>
      </div>
      <div className="glass-footer"><span className="kbd">⌃⌥⌘T</span><span>退出</span></div>
    </div>
  );
}

function MissionPanel() {
  return (
    <div className="panel mission" data-screen-label="C · 速查命令台">
      <div className="top"><span>Dandan</span><span className="close">Esc</span></div>
      <div className="editor"><span>{word}</span><span className="caret"></span></div>
      <div className="action-strip">
        <button className="launch">翻译</button>
        <button className="mini">AI</button>
        <span className="hint-key">⌘↩</span>
      </div>
      <div className="timeline">
        <div className="feed">
          <div className="feed-head"><span className="dot"></span><span className="feed-title">LOCAL DICTIONARY</span><span className="feed-time">offline</span></div>
          <div className="feed-body">
            <strong>{definition.heading}</strong><br />
            {definition.lines.map((line) => <span key={line}>{line}<br /></span>)}
            <span className="dim">离线命中 · 未调用网络</span>
          </div>
        </div>
        <div className="feed" style={{ borderBottom: 0 }}>
          <div className="feed-head"><span className="dot blue"></span><span className="feed-title">QWEN-MT-FLASH</span><span className="feed-time">manual</span></div>
          <div className="feed-body">{ai}</div>
        </div>
      </div>
      <div className="mission-footer"><span>⌘↩ translate</span><span>settings</span></div>
    </div>
  );
}

function ComparisonNotes() {
  return (
    <div className="note" data-screen-label="方向比较">
      <h3>建议</h3>
      <ul>
        <li><strong>A · 原生速查</strong>：最贴合菜单栏工具，层级清楚，改造成本最低；建议默认选它。</li>
        <li><strong>B · 玻璃工作台</strong>：品牌感最强，适合把结果当作“桌面卡片”；毛玻璃元素更多，AppKit 还原成本最高。</li>
        <li><strong>C · 速查命令台</strong>：信息效率最高，深色界面稳定，但视觉风格更偏开发者工具，不够“蛋蛋”。</li>
      </ul>
      <p style={{ margin: "8px 0 0" }}>三方向都保留：统一翻译入口、显式 AI 按钮、离线来源标注、AI 结果独立显示；不改现有请求规则。</p>
    </div>
  );
}

function App() {
  return (
    <DesignCanvas>
      <DCSection id="directions" title="蛋蛋翻译 · 界面重设计" subtitle="三个可落地方向，420 × 480 同一内容状态">
        <DCArtboard id="a" label="A · 原生速查" width={420} height={480} x={0} y={0}><NativePanel /></DCArtboard>
        <DCArtboard id="b" label="B · 玻璃工作台" width={420} height={480} x={460} y={0}><GlassPanel /></DCArtboard>
        <DCArtboard id="c" label="C · 速查命令台" width={420} height={480} x={920} y={0}><MissionPanel /></DCArtboard>
        <div style={{ padding: "72px 60px 0" }}><ComparisonNotes /></div>
      </DCSection>
    </DesignCanvas>
  );
}

ReactDOM.createRoot(document.getElementById("root")).render(<App />);

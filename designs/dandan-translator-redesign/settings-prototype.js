const $ = id => document.getElementById(id);
const defaultKey = { code: "KeyT", ctrl: true, alt: true, meta: true, shift: false, label: "⌃ ⌥ ⌘ T" };
let saved = { ...defaultKey }, pending = null, recording = false, testing = false, testTimer;
let status = "ok";
const configured = { machine: true, ai: false };
function message(text, kind = "") {
  $("key-status").textContent = text;
  $("key-status").className = `feedback ${kind}`;
}
function renderStatus() {
  $("key-label").textContent = saved.label;
  if (status === "ok") message("已注册 · 可测试实际按键响应");
  else if (status === "conflict") message("已被占用，请更换快捷键。仍可从菜单栏打开。", "error");
  else message("快捷键注册失败，请重新设置。仍可从菜单栏打开。", "error");
  $("main-hotkey").textContent = `快捷键 ${saved.label}${status === "conflict" ? " · 已被占用，点击修改" : status === "error" ? " · 不可用，点击查看" : ""}`;
  $("main-hotkey").className = `shortcut-link${status === "ok" ? "" : " warning"}`;
  $("test-hotkey").disabled = status !== "ok";
  $("scenario").value = status;
}
function stopTest() {
  testing = false; clearTimeout(testTimer); $("test-box").hidden = true;
  $("test-hotkey").textContent = "测试快捷键";
}
function endRecord() {
  recording = false; pending = null;
  $("recorder").classList.remove("recording");
  $("record-caption").textContent = "点击修改快捷键";
  $("record-actions").hidden = true; $("normal-actions").hidden = false;
  renderStatus();
}
function showSettings(tab = "hotkey") {
  stopTest(); endRecord();
  $("settings").hidden = false; $("translation").hidden = true;
  $("hotkey-pane").hidden = tab !== "hotkey"; $("services-pane").hidden = tab !== "services";
  $("tab-hotkey").setAttribute("aria-pressed", tab === "hotkey");
  $("tab-services").setAttribute("aria-pressed", tab === "services");
  for (const service of ["machine", "ai"]) {
    $(`${service}-form`).reset(); $(`${service}-confirm`).hidden = true;
    $(`${service}-message`).textContent = "";
  }
  document.querySelector(".scroll").scrollTop = 0;
}
function showMain() { stopTest(); endRecord(); $("settings").hidden = true; $("translation").hidden = false; }
function saveKey(candidate) {
  if (candidate.code === saved.code && candidate.ctrl === saved.ctrl && candidate.alt === saved.alt && candidate.meta === saved.meta && candidate.shift === saved.shift && status === "ok") {
    endRecord(); message("快捷键未改变，继续使用当前设置。"); return;
  }
  const result = $("registration").value;
  if (result !== "ok") {
    message(`${candidate.label} ${result === "conflict" ? "已被占用" : "注册失败"}，未保存。原快捷键 ${saved.label}${status === "ok" ? " 仍有效。" : " 保留，但仍不可用。"}`, "error"); return;
  }
  saved = { ...candidate }; status = "ok"; endRecord();
  message("已模拟保存，请测试实际按键响应。", "success");
}
$("recorder").onclick = () => {
  stopTest(); recording = true; pending = null;
  $("recorder").classList.add("recording"); $("key-label").textContent = "请按组合键";
  $("record-caption").textContent = "Esc 取消";
  $("record-actions").hidden = false; $("normal-actions").hidden = true; $("save-hotkey").disabled = true;
  message("请包含 ⌘、⌥ 或 ⌃；原快捷键在保存成功前不变。");
};
$("cancel-record").onclick = () => { endRecord(); $("recorder").focus(); };
$("save-hotkey").onclick = () => { if (pending) saveKey(pending); };
$("restore").onclick = () => { stopTest(); saveKey(defaultKey); };
$("test-hotkey").onclick = () => {
  stopTest(); testing = true; $("test-box").hidden = false;
  $("test-title").textContent = `请按 ${saved.label}`;
  $("test-message").textContent = "请在 8 秒内按下。原型仅检测本网页收到的按键。";
  $("end-test").textContent = "取消测试"; $("test-hotkey").textContent = "重新测试";
  testTimer = setTimeout(() => {
    testing = false; $("test-title").textContent = "未检测到按键";
    $("test-message").textContent = "可能未按下、页面失焦，或被系统 / 其他应用拦截；不能据此确定冲突。";
    $("end-test").textContent = "关闭";
  }, 8000);
};
$("end-test").onclick = stopTest;
document.addEventListener("keydown", event => {
  if (event.isComposing || event.repeat) return;
  if (event.key === "Escape") {
    if (recording) { event.preventDefault(); endRecord(); $("recorder").focus(); }
    else if (testing) { event.preventDefault(); stopTest(); }
    return;
  }
  if (recording) {
    if (["Meta", "Alt", "Control", "Shift"].includes(event.key)) return;
    event.preventDefault();
    if (!(event.ctrlKey || event.altKey || event.metaKey) || !/^(Key[A-Z]|Digit[0-9]|Space|Arrow(Up|Down|Left|Right)|F([1-9]|1[0-9]|2[0-4]))$/.test(event.code)) {
      pending = null; $("save-hotkey").disabled = true;
      message("请使用 ⌘、⌥ 或 ⌃ 搭配字母、数字、空格、方向键或功能键。", "error"); return;
    }
    const key = event.code.replace(/^Key|^Digit/, "").replace("Space", "空格").replace("ArrowUp", "↑").replace("ArrowDown", "↓").replace("ArrowLeft", "←").replace("ArrowRight", "→");
    const label = [event.ctrlKey && "⌃", event.altKey && "⌥", event.shiftKey && "⇧", event.metaKey && "⌘", key].filter(Boolean).join(" ");
    pending = { code: event.code, ctrl: event.ctrlKey, alt: event.altKey, meta: event.metaKey, shift: event.shiftKey, label };
    $("key-label").textContent = label; $("record-caption").textContent = "待保存"; $("save-hotkey").disabled = false;
    message("保存时尝试注册；失败不会替换原快捷键。");
  } else if (testing && event.code === saved.code && event.ctrlKey === saved.ctrl && event.altKey === saved.alt && event.metaKey === saved.meta && event.shiftKey === saved.shift) {
    event.preventDefault(); testing = false; clearTimeout(testTimer);
    $("test-title").textContent = "测试成功 · 本页已收到按键";
    $("test-message").textContent = "这是网页按键测试，不代表 macOS 全局快捷键已注册或没有冲突。";
    $("end-test").textContent = "完成";
  }
});
$("scenario").onchange = () => { status = $("scenario").value; stopTest(); endRecord(); };
$("preview-main").onclick = showMain; $("back").onclick = showMain;
$("open-settings").onclick = () => showSettings(); $("main-hotkey").onclick = () => { showSettings(); $("recorder").focus(); };
$("tab-hotkey").onclick = () => showSettings(); $("tab-services").onclick = () => showSettings("services");
function updateServices() {
  for (const service of ["machine", "ai"]) {
    $(`${service}-state`).textContent = configured[service] ? "已配置" : "未配置";
    $(`${service}-remove`).disabled = !configured[service];
  }
}
for (const service of ["machine", "ai"]) {
  const form = $(`${service}-form`);
  const feedback = $(`${service}-message`);
  const confirmation = $(`${service}-confirm`);
  form.onsubmit = event => {
    event.preventDefault();
    if (!$(`${service}-secret`).value.trim() || (service === "machine" && !$("access-id").value.trim())) {
      feedback.textContent = "请填写完整的演示凭据。"; return;
    }
    configured[service] = true; form.reset(); confirmation.hidden = true; updateServices();
    feedback.textContent = "已模拟保存，输入已清空；未验证服务连接。";
  };
  $(`${service}-remove`).onclick = () => { confirmation.hidden = false; };
  $(`${service}-cancel`).onclick = () => { confirmation.hidden = true; };
  $(`${service}-confirm-remove`).onclick = () => {
    configured[service] = false; form.reset(); confirmation.hidden = true; updateServices();
    feedback.textContent = "已移除演示配置，其他服务不受影响。";
  };
}
renderStatus(); updateServices();

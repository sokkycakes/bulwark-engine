"use strict";

/* Bulwark Panorama Settings UI (port of nuclide/base/data/web/settings).
 * Uses the synchronous fte_query("settings_*") engine bridge with staged edits
 * (OK / Cancel / Apply), live key capture, 15s display-mode auto-revert, live
 * mic test, HSV/RGB color picker, controller diagram, and spray preview. */
(function () {
	var SND_OK = "ui/menu_ok";
	var SND_NAV = "ui/menu_nav";
	var SND_BACK = "ui/menu_back";

	var TABS = [
		{ id: "keyboard", label: "Keyboard" },
		{ id: "controller", label: "Controller" },
		{ id: "mouse", label: "Mouse" },
		{ id: "audio", label: "Audio" },
		{ id: "video", label: "Video" },
		{ id: "voice", label: "Voice" },
		{ id: "multiplayer", label: "Multiplayer" }
	];

	var RESOLUTIONS = [
		"640x480", "800x600", "1024x768", "1280x720", "1280x960",
		"1280x1024", "1366x768", "1600x900", "1920x1080", "2560x1440", "3840x2160"
	];

	var PAD_LEFT = [
		{ key: "GP_LTRIGGER", tag: "LT" },
		{ key: "GP_LSHOULDER", tag: "LB" },
		{ key: "GP_LTHUMB", tag: "L3" },
		{ key: "GP_BACK", tag: "BACK" },
		{ key: "GP_DPAD_UP", tag: "D-UP" },
		{ key: "GP_DPAD_DOWN", tag: "D-DN" },
		{ key: "GP_DPAD_LEFT", tag: "D-LT" },
		{ key: "GP_DPAD_RIGHT", tag: "D-RT" }
	];

	var PAD_RIGHT = [
		{ key: "GP_RTRIGGER", tag: "RT" },
		{ key: "GP_RSHOULDER", tag: "RB" },
		{ key: "GP_START", tag: "START" },
		{ key: "GP_Y", tag: "Y" },
		{ key: "GP_X", tag: "X" },
		{ key: "GP_B", tag: "B" },
		{ key: "GP_A", tag: "A" },
		{ key: "GP_RTHUMB", tag: "R3" }
	];

	var COLOR_PRESETS = [
		"#ffffff", "#cccccc", "#808080", "#333333",
		"#e03030", "#f07020", "#f0c830", "#40c850",
		"#44aa99", "#3090f0", "#7050e0", "#e040a0"
	];

	var activeTab = "keyboard";
	var snapshot = null;
	var spraysData = null;

	/* Staged edits */
	var pendingCvars = {};
	var pendingBinds = {};    /* keyName (exact engine name) -> cmd ("" to unbind) */
	var pendingSpray = null;  /* null = unchanged, string = new path */
	var micActive = false;

	/* Keyboard table selection */
	var selectedCmd = null;
	var lastClickCmd = null;
	var lastClickTime = 0;
	var kbRowPanels = {};

	/* Active popup / modal state */
	var popupOpen = false;
	var modalKind = null;     /* null | "capture" | "defaults" | "video" | "advanced" */
	var captureCmd = null;
	var captureIsPad = false;
	var capturePadKey = null;
	var captureGen = 0;
	var videoGen = 0;
	var videoSeconds = 0;
	var closeAfterVideo = false;
	var videoCountdownLbl = null;

	/* Root DOM refs */
	var root = $("#SettingsRoot");
	var tabsEl = $("#SettingsTabs");
	var bodyEl = $("#SettingsBody");
	var statusEl = $("#SettingsStatus");
	var btnOk = $("#BtnOk");
	var btnCancel = $("#BtnCancel");
	var btnApply = $("#BtnApply");
	var btnClose = $("#SettingsCloseBtn");
	var popupBackdrop = $("#PopupBackdrop");
	var popupPanel = $("#PopupPanel");
	var modalBackdrop = $("#ModalBackdrop");
	var modalBox = $("#ModalBox");
	var modalTitle = $("#ModalTitle");
	var modalBody = $("#ModalBody");
	var modalFooter = $("#ModalFooter");
	var modalCloseBtn = $("#ModalCloseBtn");

	/* --- Bridge helpers ----------------------------------------------------- */

	function sfx(name) {
		try { fte_query("localsound:" + name); } catch (e) {}
	}

	function queryJson(req) {
		try {
			var raw = fte_query(req);
			if (!raw) return null;
			return JSON.parse(raw);
		} catch (e) {
			return null;
		}
	}

	function setStatus(text, cls) {
		statusEl.text = text || "";
		statusEl.SetHasClass("is-warn", cls === "warn");
		statusEl.SetHasClass("is-accent", cls === "accent");
	}

	/* --- Snapshot / Staged state helpers ------------------------------------ */

	function loadSnapshot() {
		var d = queryJson("settings_get");
		if (!d) {
			snapshot = { cvars: {}, actions: [], defaults: {}, binds: {}, padBinds: {}, bindsAvailable: false, mic: false, video: { pending: false, seconds: 0 } };
		} else {
			snapshot = d;
		}
		micActive = !!snapshot.mic;
		spraysData = queryJson("settings_sprays") || { current: "", limit: 7680, sprays: [] };
	}

	function cvarExists(name) {
		var entry = snapshot && snapshot.cvars && snapshot.cvars[name];
		return !!(entry && entry[1]);
	}

	function origCvar(name) {
		var entry = snapshot && snapshot.cvars && snapshot.cvars[name];
		return entry ? String(entry[0]) : "";
	}

	function getCvar(name) {
		if (Object.prototype.hasOwnProperty.call(pendingCvars, name))
			return pendingCvars[name];
		return origCvar(name);
	}

	function setCvar(name, value) {
		var str = String(value);
		if (str === origCvar(name))
			delete pendingCvars[name];
		else
			pendingCvars[name] = str;
		updateDirtyUI();
	}

	function getNum(name, fallback) {
		var v = parseFloat(getCvar(name));
		return isNaN(v) ? fallback : v;
	}

	function getBool(name) {
		var v = parseFloat(getCvar(name));
		return !isNaN(v) && v !== 0;
	}

	function getSpray() {
		if (pendingSpray !== null)
			return pendingSpray;
		return (spraysData && spraysData.current) ? spraysData.current : origCvar("_cl_playerspray");
	}

	function setSpray(path) {
		var orig = (spraysData && spraysData.current) ? spraysData.current : origCvar("_cl_playerspray");
		if (path === orig)
			pendingSpray = null;
		else
			pendingSpray = path;
		updateDirtyUI();
	}

	/* Build effective keyboard+mouse bind table (cmd -> [key1, key2]) merging snapshot + pendingBinds */
	function computeKeyBinds() {
		var keyToCmd = {};
		var src = (snapshot && snapshot.binds) || {};
		var cmds = Object.keys(src);
		for (var i = 0; i < cmds.length; i++) {
			var cmd = cmds[i];
			var arr = src[cmd] || [];
			for (var j = 0; j < arr.length; j++)
				keyToCmd[arr[j]] = cmd;
		}
		var pkeys = Object.keys(pendingBinds);
		for (var k = 0; k < pkeys.length; k++) {
			var pk = pkeys[k];
			if (pk.indexOf("GP_") === 0)
				continue;
			var pv = pendingBinds[pk];
			if (pv)
				keyToCmd[pk] = pv;
			else
				delete keyToCmd[pk];
		}
		var out = {};
		var allKeys = Object.keys(keyToCmd);
		for (var m = 0; m < allKeys.length; m++) {
			var kn = allKeys[m];
			var c = keyToCmd[kn];
			var key = c.toLowerCase();
			if (!out[key]) out[key] = [];
			if (out[key].length < 2) out[key].push(kn);
		}
		return out;
	}

	function computePadBinds() {
		var map = {};
		var src = (snapshot && snapshot.padBinds) || {};
		var keys = Object.keys(src);
		for (var i = 0; i < keys.length; i++)
			map[keys[i]] = src[keys[i]];
		var pkeys = Object.keys(pendingBinds);
		for (var j = 0; j < pkeys.length; j++) {
			var pk = pkeys[j];
			if (pk.indexOf("GP_") !== 0)
				continue;
			if (pendingBinds[pk])
				map[pk] = pendingBinds[pk];
			else
				delete map[pk];
		}
		return map;
	}

	function stageKeyBind(keyName, cmd) {
		pendingBinds[keyName] = cmd || "";
		updateDirtyUI();
	}

	function dirtyCount() {
		var n = Object.keys(pendingCvars).length + Object.keys(pendingBinds).length;
		if (pendingSpray !== null) n++;
		return n;
	}

	function isDirty() {
		return dirtyCount() > 0;
	}

	function updateDirtyUI() {
		var n = dirtyCount();
		btnApply.enabled = n > 0;
		btnApply.SetHasClass("is-disabled", n === 0);
		if (n > 0)
			setStatus(n + (n === 1 ? " unsaved change" : " unsaved changes"), "accent");
		else
			setStatus("", "");
	}

	function clearStaged() {
		pendingCvars = {};
		pendingBinds = {};
		pendingSpray = null;
	}

	/* --- Color parsing / conversion helpers --------------------------------- */

	function clamp(v, lo, hi) { return v < lo ? lo : (v > hi ? hi : v); }

	function hex2(n) {
		var s = clamp(Math.round(n), 0, 255).toString(16);
		return s.length < 2 ? "0" + s : s;
	}

	function rgbToHex(r, g, b) {
		return "#" + hex2(r) + hex2(g) + hex2(b);
	}

	/* Parse Quake 0-13 palette, 0xRRGGBB, #RRGGBB, or "R G B" into [r,g,b] */
	var QUAKE_PAL = [
		[200, 200, 200], [160, 120, 70], [110, 110, 175], [90, 125, 70],
		[155, 50, 50], [175, 130, 50], [200, 100, 80], [200, 130, 100],
		[155, 95, 155], [160, 75, 130], [180, 150, 120], [85, 145, 125],
		[210, 185, 45], [55, 90, 210]
	];

	function parseColorCvar(raw) {
		var s = String(raw || "").trim();
		if (/^#[0-9a-fA-F]{6}$/.test(s)) {
			return [parseInt(s.slice(1, 3), 16), parseInt(s.slice(3, 5), 16), parseInt(s.slice(5, 7), 16)];
		}
		if (/^0x[0-9a-fA-F]{1,6}$/i.test(s)) {
			var n = parseInt(s, 16);
			return [(n >> 16) & 255, (n >> 8) & 255, n & 255];
		}
		var parts = s.split(/\s+/);
		if (parts.length >= 3) {
			var r = parseFloat(parts[0]), g = parseFloat(parts[1]), b = parseFloat(parts[2]);
			if (!isNaN(r) && !isNaN(g) && !isNaN(b)) {
				if (r <= 1 && g <= 1 && b <= 1 && (s.indexOf(".") >= 0))
					return [clamp(Math.round(r * 255), 0, 255), clamp(Math.round(g * 255), 0, 255), clamp(Math.round(b * 255), 0, 255)];
				return [clamp(Math.round(r), 0, 255), clamp(Math.round(g), 0, 255), clamp(Math.round(b), 0, 255)];
			}
		}
		var idx = parseInt(s, 10);
		if (!isNaN(idx) && idx >= 0 && idx < QUAKE_PAL.length)
			return QUAKE_PAL[idx].slice();
		return [255, 255, 255];
	}

	function formatColorCvar(cvarName, r, g, b) {
		if (cvarName === "crosshaircolor")
			return clamp(Math.round(r), 0, 255) + " " + clamp(Math.round(g), 0, 255) + " " + clamp(Math.round(b), 0, 255);
		return "0x" + hex2(r) + hex2(g) + hex2(b);
	}

	function formatKeyLabel(k) {
		if (!k) return "";
		var u = String(k).toUpperCase();
		if (u === "SPACE") return "Space";
		if (u === "ENTER") return "Enter";
		if (u === "TAB") return "Tab";
		if (u === "BACKSPACE") return "Backspace";
		if (u === "MOUSE1") return "Mouse 1";
		if (u === "MOUSE2") return "Mouse 2";
		if (u === "MOUSE3") return "Mouse 3";
		if (u === "MWHEELUP") return "Wheel Up";
		if (u === "MWHEELDOWN") return "Wheel Down";
		if (u === "UPARROW") return "Up Arrow";
		if (u === "DOWNARROW") return "Down Arrow";
		if (u === "LEFTARROW") return "Left Arrow";
		if (u === "RIGHTARROW") return "Right Arrow";
		if (u === "LSHIFT" || u === "SHIFT") return "Shift";
		if (u === "LCTRL" || u === "CTRL") return "Ctrl";
		if (u === "LALT" || u === "ALT") return "Alt";
		if (u.length === 1) return u;
		return u;
	}

	function labelForCommand(cmd) {
		if (!cmd) return "Unbound";
		var acts = (snapshot && snapshot.actions) || [];
		var low = cmd.toLowerCase();
		for (var i = 0; i < acts.length; i++) {
			if (!acts[i].heading && acts[i].cmd && acts[i].cmd.toLowerCase() === low)
				return acts[i].label;
		}
		return cmd;
	}

	/* --- Apply / Close pipeline --------------------------------------------- */

	function applyStaged(closeOnDone) {
		if (!isDirty()) {
			if (closeOnDone) closeSettings();
			return;
		}
		var lines = [];
		var ckeys = Object.keys(pendingCvars);
		for (var i = 0; i < ckeys.length; i++)
			lines.push("c\t" + ckeys[i] + "\t" + pendingCvars[ckeys[i]]);
		var bkeys = Object.keys(pendingBinds);
		for (var j = 0; j < bkeys.length; j++)
			lines.push("b\t" + bkeys[j] + "\t" + pendingBinds[bkeys[j]]);
		if (pendingSpray !== null)
			lines.push("s\t" + pendingSpray);

		var payload = lines.join("\n");
		fte_query("settings_stage:reset");
		var CHUNK = 900;
		var offset = 0;
		while (payload.length - offset > CHUNK) {
			fte_query("settings_stage:" + payload.slice(offset, offset + CHUNK));
			offset += CHUNK;
		}
		var res = queryJson("settings_apply:" + payload.slice(offset));
		clearStaged();
		loadSnapshot();
		renderActiveTab();
		updateDirtyUI();

		if (res && res.videoConfirm) {
			closeAfterVideo = !!closeOnDone;
			openVideoConfirmModal(res.seconds || 15);
			return;
		}
		if (res && res.errors && res.errors.length > 0) {
			setStatus("Applied with warnings: " + res.errors[0], "warn");
		} else {
			setStatus("Settings saved.", "accent");
		}
		if (closeOnDone)
			closeSettings();
	}

	function closeSettings() {
		if (micActive) {
			fte_query("settings_mic:0");
			micActive = false;
		}
		fte_query("settings_close");
	}

	/* --- Reusable UI builders ----------------------------------------------- */

	function addSection(parent, title, isFirst) {
		var lbl = $.CreatePanel("Label", parent, "", {
			class: isFirst ? "s-section first" : "s-section",
			text: title
		});
		return lbl;
	}

	function addToggle(parent, label, checked, disabled, onChange) {
		var row = $.CreatePanel("Panel", parent, "", { class: disabled ? "s-toggle-row is-disabled" : "s-toggle-row" });
		var btn = $.CreatePanel("Button", row, "", { class: checked ? "s-check-btn is-checked" : "s-check-btn" });
		var box = $.CreatePanel("Panel", btn, "", { class: "s-check-box" });
		$.CreatePanel("Panel", box, "", { class: "s-check-mark" });
		$.CreatePanel("Label", btn, "", { class: "s-check-label", text: label });
		var state = !!checked;
		if (!disabled) {
			btn.SetPanelEvent("onactivate", function () {
				state = !state;
				btn.SetHasClass("is-checked", state);
				sfx(SND_NAV);
				onChange(state);
			});
		}
		return row;
	}

	function addSliderRow(parent, label, min, max, step, value, fmt, disabled, onChange) {
		var row = $.CreatePanel("Panel", parent, "", { class: disabled ? "s-row is-disabled" : "s-row" });
		$.CreatePanel("Label", row, "", { class: "s-label", text: label });
		var wrap = $.CreatePanel("Panel", row, "", { class: "s-slider-wrap" });
		var cur = clamp(value, min, max);
		var slider = $.CreatePanel("Slider", wrap, "", {
			class: "s-slider",
			min: String(min),
			max: String(max),
			value: String(cur)
		});
		var valLbl = $.CreatePanel("Label", wrap, "", {
			class: "s-slider-val",
			text: fmt ? fmt(cur) : String(cur)
		});
		if (!disabled) {
			slider.SetPanelEvent("onvaluechanged", function () {
				var raw = parseFloat(slider.GetAttributeString("value", String(cur)));
				if (isNaN(raw)) return;
				var snapped = step > 0 ? Math.round((raw - min) / step) * step + min : raw;
				snapped = clamp(parseFloat(snapped.toFixed(4)), min, max);
				valLbl.text = fmt ? fmt(snapped) : String(snapped);
				onChange(snapped);
			});
		}
		return row;
	}

	function addSelectRow(parent, label, options, currentVal, disabled, onChange) {
		var row = $.CreatePanel("Panel", parent, "", { class: disabled ? "s-row is-disabled" : "s-row" });
		$.CreatePanel("Label", row, "", { class: "s-label", text: label });
		var ctrl = $.CreatePanel("Panel", row, "", { class: "s-ctrl" });
		var btn = $.CreatePanel("Button", ctrl, "", { class: "s-select-btn" });
		var curLabel = String(currentVal);
		for (var i = 0; i < options.length; i++) {
			if (String(options[i].value).toLowerCase() === String(currentVal).toLowerCase()) {
				curLabel = options[i].label;
				break;
			}
		}
		var txt = $.CreatePanel("Label", btn, "", { class: "s-select-text", text: curLabel });
		$.CreatePanel("Label", btn, "", { class: "s-select-arrow", text: "▼" });
		if (!disabled) {
			btn.SetPanelEvent("onactivate", function () {
				sfx(SND_NAV);
				openSelectPopup(label, options, currentVal, function (opt) {
					currentVal = opt.value;
					txt.text = opt.label;
					onChange(opt.value);
				});
			});
		}
		return row;
	}

	function addTextRow(parent, label, value, disabled, onChange) {
		var row = $.CreatePanel("Panel", parent, "", { class: disabled ? "s-row is-disabled" : "s-row" });
		$.CreatePanel("Label", row, "", { class: "s-label", text: label });
		var ctrl = $.CreatePanel("Panel", row, "", { class: "s-ctrl" });
		var entry = $.CreatePanel("TextEntry", ctrl, "", { class: "s-input" });
		entry.text = value || "";
		if (!disabled) {
			entry.SetPanelEvent("ontextentrychange", function () {
				onChange(entry.text);
			});
		}
		return row;
	}

	function addColorRow(parent, label, cvarName, disabled) {
		var row = $.CreatePanel("Panel", parent, "", { class: disabled ? "s-row is-disabled" : "s-row" });
		$.CreatePanel("Label", row, "", { class: "s-label", text: label });
		var ctrl = $.CreatePanel("Panel", row, "", { class: "s-ctrl" });
		var rgb = parseColorCvar(getCvar(cvarName));
		var hex = rgbToHex(rgb[0], rgb[1], rgb[2]);

		var btn = $.CreatePanel("Button", ctrl, "", { class: "swatch-btn" });
		var chip = $.CreatePanel("Panel", btn, "", { class: "swatch-chip" });
		chip.style.backgroundColor = hex;
		var hexLbl = $.CreatePanel("Label", btn, "", { class: "swatch-hex", text: hex.toUpperCase() });

		if (!disabled) {
			btn.SetPanelEvent("onactivate", function () {
				sfx(SND_NAV);
				var curRgb = parseColorCvar(getCvar(cvarName));
				openColorPopup(label, curRgb, function (r, g, b) {
					var nh = rgbToHex(r, g, b);
					chip.style.backgroundColor = nh;
					hexLbl.text = nh.toUpperCase();
					setCvar(cvarName, formatColorCvar(cvarName, r, g, b));
				});
			});
		}
		return row;
	}

	/* --- Popups (Select Dropdown & Color Picker) ---------------------------- */

	function closePopup() {
		popupOpen = false;
		popupPanel.RemoveAndDeleteChildren();
		popupBackdrop.SetHasClass("hidden", true);
	}

	function openSelectPopup(title, options, currentVal, onPick) {
		popupPanel.RemoveAndDeleteChildren();
		$.CreatePanel("Label", popupPanel, "", { class: "popup-title", text: title });
		var list = $.CreatePanel("Panel", popupPanel, "", { class: "popup-list" });
		for (var i = 0; i < options.length; i++) {
			(function (opt) {
				var sel = String(opt.value).toLowerCase() === String(currentVal).toLowerCase();
				var row = $.CreatePanel("Button", list, "", { class: sel ? "popup-opt is-selected" : "popup-opt" });
				$.CreatePanel("Label", row, "", { text: opt.label });
				row.SetPanelEvent("onactivate", function () {
					sfx(SND_OK);
					closePopup();
					onPick(opt);
				});
			})(options[i]);
		}
		popupOpen = true;
		popupBackdrop.SetHasClass("hidden", false);
	}

	function openColorPopup(title, initialRgb, onCommit) {
		popupPanel.RemoveAndDeleteChildren();
		$.CreatePanel("Label", popupPanel, "", { class: "popup-title", text: title });

		var r = initialRgb[0], g = initialRgb[1], b = initialRgb[2];

		var topRow = $.CreatePanel("Panel", popupPanel, "", { class: "cp-preview-row" });
		var bigSwatch = $.CreatePanel("Panel", topRow, "", { class: "cp-swatch-big" });
		var hexEntry = $.CreatePanel("TextEntry", topRow, "", { class: "cp-hex-input" });

		var presets = $.CreatePanel("Panel", popupPanel, "", { class: "cp-presets" });
		var sR, sG, sB, lR, lG, lB;

		function syncUI(fromHex) {
			var hx = rgbToHex(r, g, b).toUpperCase();
			bigSwatch.style.backgroundColor = hx;
			if (!fromHex) hexEntry.text = hx;
			if (sR) { sR.SetAttributeString("value", String(r)); lR.text = String(r); }
			if (sG) { sG.SetAttributeString("value", String(g)); lG.text = String(g); }
			if (sB) { sB.SetAttributeString("value", String(b)); lB.text = String(b); }
		}

		for (var i = 0; i < COLOR_PRESETS.length; i++) {
			(function (ph) {
				var c = $.CreatePanel("Button", presets, "", { class: "cp-preset-chip" });
				c.style.backgroundColor = ph;
				c.SetPanelEvent("onactivate", function () {
					sfx(SND_NAV);
					var p = parseColorCvar(ph);
					r = p[0]; g = p[1]; b = p[2];
					syncUI(false);
				});
			})(COLOR_PRESETS[i]);
		}

		function addChannel(name, initVal, setter) {
			var ch = $.CreatePanel("Panel", popupPanel, "", { class: "cp-ch-row" });
			$.CreatePanel("Label", ch, "", { class: "cp-ch-lbl", text: name });
			var sl = $.CreatePanel("Slider", ch, "", { class: "s-slider", min: "0", max: "255", value: String(initVal) });
			var vl = $.CreatePanel("Label", ch, "", { class: "s-slider-val", text: String(initVal) });
			sl.SetPanelEvent("onvaluechanged", function () {
				var v = clamp(Math.round(parseFloat(sl.GetAttributeString("value", "0")) || 0), 0, 255);
				setter(v);
				vl.text = String(v);
				var hx = rgbToHex(r, g, b).toUpperCase();
				bigSwatch.style.backgroundColor = hx;
				hexEntry.text = hx;
			});
			return [sl, vl];
		}

		var rr = addChannel("R", r, function (v) { r = v; }); sR = rr[0]; lR = rr[1];
		var gg = addChannel("G", g, function (v) { g = v; }); sG = gg[0]; lG = gg[1];
		var bb = addChannel("B", b, function (v) { b = v; }); sB = bb[0]; lB = bb[1];

		hexEntry.SetPanelEvent("ontextentrychange", function () {
			var s = String(hexEntry.text || "").trim();
			if (/^#?[0-9a-fA-F]{6}$/.test(s)) {
				if (s[0] !== "#") s = "#" + s;
				var p = parseColorCvar(s);
				r = p[0]; g = p[1]; b = p[2];
				syncUI(true);
			}
		});

		syncUI(false);

		var btns = $.CreatePanel("Panel", popupPanel, "", { class: "cp-btn-row" });
		var okB = $.CreatePanel("Button", btns, "", { class: "s-btn s-btn-primary s-btn-inline" });
		$.CreatePanel("Label", okB, "", { text: "OK" });
		okB.SetPanelEvent("onactivate", function () {
			sfx(SND_OK);
			closePopup();
			onCommit(r, g, b);
		});
		var canB = $.CreatePanel("Button", btns, "", { class: "s-btn s-btn-inline" });
		$.CreatePanel("Label", canB, "", { text: "Cancel" });
		canB.SetPanelEvent("onactivate", function () {
			sfx(SND_BACK);
			closePopup();
		});

		popupOpen = true;
		popupBackdrop.SetHasClass("hidden", false);
	}

	/* --- Modals (Key Capture, Defaults Confirm, Video Confirm, Advanced) ---- */

	function closeModal() {
		if (modalKind === "capture") {
			captureGen++;
			fte_query("settings_capture:cancel");
		}
		if (modalKind === "video") {
			videoGen++;
			videoCountdownLbl = null;
		}
		modalKind = null;
		modalBody.RemoveAndDeleteChildren();
		modalFooter.RemoveAndDeleteChildren();
		modalBox.SetHasClass("is-wide", false);
		modalBackdrop.SetHasClass("hidden", true);
	}

	function openKeyCaptureModal(cmd, actionLabel, isPad, padKey) {
		closeModal();
		modalKind = "capture";
		captureCmd = cmd;
		captureIsPad = !!isPad;
		capturePadKey = padKey || null;
		modalTitle.text = isPad ? "REBIND CONTROLLER BUTTON" : "EDIT KEY BINDING";

		$.CreatePanel("Label", modalBody, "", {
			class: "modal-msg",
			text: "Action: " + actionLabel
		});
		$.CreatePanel("Label", modalBody, "", {
			class: "modal-sub",
			text: "Press any key, mouse button, wheel, or gamepad button. Press Escape to cancel."
		});
		var capBox = $.CreatePanel("Panel", modalBody, "", { class: "modal-capture-box" });
		$.CreatePanel("Label", capBox, "", { text: "Listening for input…" });

		var cancelBtn = $.CreatePanel("Button", modalFooter, "", { class: "s-btn" });
		$.CreatePanel("Label", cancelBtn, "", { text: "Cancel" });
		cancelBtn.SetPanelEvent("onactivate", function () {
			sfx(SND_BACK);
			closeModal();
		});

		modalBackdrop.SetHasClass("hidden", false);
		fte_query("settings_capture:start");

		var gen = ++captureGen;
		function pollCapture() {
			if (gen !== captureGen || modalKind !== "capture")
				return;
			var res = queryJson("settings_capture:poll");
			if (!res || res.state === "armed") {
				$.Schedule(0.05, pollCapture);
				return;
			}
			closeModal();
			if (res.state === "cancelled") {
				sfx(SND_BACK);
				setStatus("Key capture cancelled.", "");
				return;
			}
			if (res.state === "timeout") {
				sfx(SND_BACK);
				setStatus("Key capture timed out.", "warn");
				return;
			}
			if (res.state === "done") {
				if (res.reserved) {
					sfx(SND_BACK);
					setStatus("The console key (`) is reserved and cannot be bound.", "warn");
					return;
				}
				if (!res.valid || !res.key) {
					sfx(SND_BACK);
					setStatus("That key cannot be bound.", "warn");
					return;
				}
				assignCapturedKey(res.key, captureCmd);
				sfx(SND_OK);
			}
		}
		$.Schedule(0.05, pollCapture);
	}

	function assignCapturedKey(newKey, cmd) {
		var isPadKey = newKey.indexOf("GP_") === 0;
		if (isPadKey) {
			stageKeyBind(newKey, cmd);
		} else {
			/* Keep at most 2 keyboard/mouse keys per command: push newKey into primary/alternate */
			var binds = computeKeyBinds();
			var existing = (binds[cmd.toLowerCase()] || []).slice();
			if (existing.indexOf(newKey) < 0) {
				if (existing.length >= 2)
					stageKeyBind(existing[1], ""); /* drop old alternate */
				stageKeyBind(newKey, cmd);
			}
		}
		renderActiveTab();
		setStatus("Staged " + formatKeyLabel(newKey) + " → " + labelForCommand(cmd), "accent");
	}

	function openDefaultsModal() {
		closeModal();
		modalKind = "defaults";
		modalTitle.text = "RESTORE DEFAULT KEYS";
		$.CreatePanel("Label", modalBody, "", {
			class: "modal-msg",
			text: "Reset all keyboard and mouse bindings to the game defaults?"
		});
		$.CreatePanel("Label", modalBody, "", {
			class: "modal-sub",
			text: "Changes will be staged until you click Apply or OK."
		});

		var yesBtn = $.CreatePanel("Button", modalFooter, "", { class: "s-btn s-btn-primary" });
		$.CreatePanel("Label", yesBtn, "", { text: "Use Defaults" });
		yesBtn.SetPanelEvent("onactivate", function () {
			sfx(SND_OK);
			stageDefaultKeys();
			closeModal();
			renderActiveTab();
		});

		var noBtn = $.CreatePanel("Button", modalFooter, "", { class: "s-btn" });
		$.CreatePanel("Label", noBtn, "", { text: "Cancel" });
		noBtn.SetPanelEvent("onactivate", function () {
			sfx(SND_BACK);
			closeModal();
		});
		modalBackdrop.SetHasClass("hidden", false);
	}

	function stageDefaultKeys() {
		var defs = (snapshot && snapshot.defaults) || {};
		/* Clear current non-pad binds */
		var cur = computeKeyBinds();
		var cmds = Object.keys(cur);
		for (var i = 0; i < cmds.length; i++) {
			var ks = cur[cmds[i]];
			for (var j = 0; j < ks.length; j++)
				pendingBinds[ks[j]] = "";
		}
		/* Apply defaults */
		var dkeys = Object.keys(defs);
		for (var k = 0; k < dkeys.length; k++)
			pendingBinds[dkeys[k]] = defs[dkeys[k]];
		updateDirtyUI();
	}

	function openVideoConfirmModal(seconds) {
		closeModal();
		modalKind = "video";
		videoSeconds = seconds || 15;
		modalTitle.text = "KEEP DISPLAY SETTINGS?";

		$.CreatePanel("Label", modalBody, "", {
			class: "modal-msg",
			text: "Do you want to keep these display settings?"
		});
		videoCountdownLbl = $.CreatePanel("Label", modalBody, "", {
			class: "modal-sub",
			text: "Reverting automatically in " + videoSeconds + " seconds…"
		});

		var keepBtn = $.CreatePanel("Button", modalFooter, "", { class: "s-btn s-btn-primary" });
		$.CreatePanel("Label", keepBtn, "", { text: "Keep Changes" });
		keepBtn.SetPanelEvent("onactivate", function () {
			sfx(SND_OK);
			fte_query("settings_video:keep");
			closeModal();
			loadSnapshot();
			renderActiveTab();
			setStatus("Display settings saved.", "accent");
			if (closeAfterVideo) {
				closeAfterVideo = false;
				closeSettings();
			}
		});

		var revBtn = $.CreatePanel("Button", modalFooter, "", { class: "s-btn" });
		$.CreatePanel("Label", revBtn, "", { text: "Revert" });
		revBtn.SetPanelEvent("onactivate", function () {
			sfx(SND_BACK);
			closeAfterVideo = false;
			fte_query("settings_video:revert");
			closeModal();
			loadSnapshot();
			renderActiveTab();
			setStatus("Display settings reverted.", "warn");
		});

		modalBackdrop.SetHasClass("hidden", false);

		var gen = ++videoGen;
		function tickVideo() {
			if (gen !== videoGen || modalKind !== "video")
				return;
			var d = queryJson("settings_get");
			if (!d || !d.video || !d.video.pending) {
				closeAfterVideo = false;
				closeModal();
				loadSnapshot();
				renderActiveTab();
				setStatus("Display settings reverted.", "warn");
				return;
			}
			videoSeconds = d.video.seconds;
			if (videoCountdownLbl)
				videoCountdownLbl.text = "Reverting automatically in " + videoSeconds + (videoSeconds === 1 ? " second…" : " seconds…");
			$.Schedule(0.5, tickVideo);
		}
		$.Schedule(0.5, tickVideo);
	}

	function openAdvancedModal() {
		closeModal();
		modalKind = "advanced";
		modalBox.SetHasClass("is-wide", true);
		modalTitle.text = "ADVANCED MULTIPLAYER OPTIONS";

		addSection(modalBody, "Network", true);
		addSelectRow(modalBody, "Connection Rate", [
			{ label: "Modem (5,000)", value: "5000" },
			{ label: "ISDN (10,000)", value: "10000" },
			{ label: "DSL (25,000)", value: "25000" },
			{ label: "Fast (50,000)", value: "50000" },
			{ label: "LAN (100,000)", value: "100000" }
		], getCvar("rate") || "25000", !cvarExists("rate"), function (v) { setCvar("rate", v); });

		addSection(modalBody, "Weapon & Viewmodel", false);
		addSliderRow(modalBody, "Viewmodel FOV", 50, 120, 1, getNum("r_viewmodel_fov", 75),
			function (v) { return v === 0 ? "Auto" : String(Math.round(v)); }, !cvarExists("r_viewmodel_fov"),
			function (v) { setCvar("r_viewmodel_fov", Math.round(v)); });
		addSliderRow(modalBody, "Viewmodel Scale", 0.5, 2.0, 0.05, getNum("cg_viewmodelScale", 1.0),
			function (v) { return v.toFixed(2) + "x"; }, !cvarExists("cg_viewmodelScale"),
			function (v) { setCvar("cg_viewmodelScale", v.toFixed(2)); });
		addSliderRow(modalBody, "Viewmodel Bob / Sway", 0.0, 2.0, 0.05, getNum("cg_viewmodelMotionScale", 1.0),
			function (v) { return Math.round(v * 100) + "%"; }, !cvarExists("cg_viewmodelMotionScale"),
			function (v) { setCvar("cg_viewmodelMotionScale", v.toFixed(2)); });
		addSelectRow(modalBody, "Viewmodel Lag", [
			{ label: "Off", value: "0" },
			{ label: "Classic", value: "1" },
			{ label: "Smooth", value: "2" }
		], getCvar("cg_viewmodelLag") || "1", !cvarExists("cg_viewmodelLag"), function (v) { setCvar("cg_viewmodelLag", v); });

		addSection(modalBody, "HUD & Feedback", false);
		addSelectRow(modalBody, "HUD Aspect Ratio", [
			{ label: "Fill Screen (Native)", value: "0" },
			{ label: "4:3 Centered", value: "1.34" },
			{ label: "16:10 Centered", value: "1.6" },
			{ label: "16:9 Centered", value: "1.78" }
		], getCvar("cg_hudAspect") || "0", !cvarExists("cg_hudAspect"), function (v) { setCvar("cg_hudAspect", v); });
		addToggle(modalBody, "Damage View Shake", getBool("cg_damageShake"), !cvarExists("cg_damageShake"),
			function (v) { setCvar("cg_damageShake", v ? "1" : "0"); });
		addToggle(modalBody, "Show HUD", getBool("cl_drawhud"), !cvarExists("cl_drawhud"),
			function (v) { setCvar("cl_drawhud", v ? "1" : "0"); });
		addToggle(modalBody, "Show FPS Counter", getBool("cl_showfps"), !cvarExists("cl_showfps"),
			function (v) { setCvar("cl_showfps", v ? "1" : "0"); });

		var doneBtn = $.CreatePanel("Button", modalFooter, "", { class: "s-btn s-btn-primary" });
		$.CreatePanel("Label", doneBtn, "", { text: "Done" });
		doneBtn.SetPanelEvent("onactivate", function () {
			sfx(SND_OK);
			closeModal();
		});

		modalBackdrop.SetHasClass("hidden", false);
	}

	/* --- Tab Renderers ------------------------------------------------------ */

	function renderKeyboardTab() {
		var wrap = $.CreatePanel("Panel", bodyEl, "", { class: "kb-wrap" });

		var head = $.CreatePanel("Panel", wrap, "", { class: "kb-head" });
		$.CreatePanel("Label", head, "", { class: "kb-col-act", text: "Action" });
		$.CreatePanel("Label", head, "", { class: "kb-col-key", text: "Key / Button" });
		$.CreatePanel("Label", head, "", { class: "kb-col-alt", text: "Alternate" });

		var list = $.CreatePanel("Panel", wrap, "", { class: "kb-list" });
		var binds = computeKeyBinds();
		var actions = (snapshot && snapshot.actions) || [];
		kbRowPanels = {};

		var firstActionCmd = null;
		for (var i = 0; i < actions.length; i++) {
			var item = actions[i];
			if (item.heading) {
				var h = $.CreatePanel("Panel", list, "", { class: "kb-heading" });
				$.CreatePanel("Label", h, "", { text: item.heading });
				continue;
			}
			if (!firstActionCmd) firstActionCmd = item.cmd;
			if (!selectedCmd) selectedCmd = item.cmd;

			(function (act) {
				var ks = binds[act.cmd.toLowerCase()] || [];
				var isSel = selectedCmd && selectedCmd.toLowerCase() === act.cmd.toLowerCase();
				var row = $.CreatePanel("Button", list, "", { class: isSel ? "kb-row is-selected" : "kb-row" });
				$.CreatePanel("Label", row, "", { class: "kb-col-act", text: act.label });
				$.CreatePanel("Label", row, "", {
					class: ks[0] ? "kb-col-key kb-key-cell" : "kb-col-key kb-empty",
					text: ks[0] ? formatKeyLabel(ks[0]) : "—"
				});
				$.CreatePanel("Label", row, "", {
					class: ks[1] ? "kb-col-alt kb-key-cell" : "kb-col-alt kb-empty",
					text: ks[1] ? formatKeyLabel(ks[1]) : ""
				});
				kbRowPanels[act.cmd.toLowerCase()] = row;

				row.SetPanelEvent("onactivate", function () {
					var now = Date.now();
					var dbl = lastClickCmd === act.cmd && (now - lastClickTime) < 400;
					lastClickCmd = act.cmd;
					lastClickTime = now;
					selectedCmd = act.cmd;
					var rkeys = Object.keys(kbRowPanels);
					for (var r = 0; r < rkeys.length; r++)
						kbRowPanels[rkeys[r]].SetHasClass("is-selected", rkeys[r] === act.cmd.toLowerCase());
					if (dbl) {
						sfx(SND_OK);
						openKeyCaptureModal(act.cmd, act.label, false, null);
					} else {
						sfx(SND_NAV);
					}
				});
			})(item);
		}

		var bar = $.CreatePanel("Panel", wrap, "", { class: "kb-bar" });
		var btnEdit = $.CreatePanel("Button", bar, "", { class: "s-btn s-btn-primary s-btn-inline" });
		$.CreatePanel("Label", btnEdit, "", { text: "Edit Key" });
		btnEdit.SetPanelEvent("onactivate", function () {
			if (!selectedCmd) return;
			sfx(SND_OK);
			openKeyCaptureModal(selectedCmd, labelForCommand(selectedCmd), false, null);
		});

		var btnClear = $.CreatePanel("Button", bar, "", { class: "s-btn s-btn-inline" });
		$.CreatePanel("Label", btnClear, "", { text: "Clear Key" });
		btnClear.SetPanelEvent("onactivate", function () {
			if (!selectedCmd) return;
			var cur = computeKeyBinds();
			var ks = cur[selectedCmd.toLowerCase()] || [];
			if (ks.length === 0) return;
			for (var k = 0; k < ks.length; k++)
				stageKeyBind(ks[k], "");
			sfx(SND_BACK);
			renderActiveTab();
		});

		var btnDef = $.CreatePanel("Button", bar, "", { class: "s-btn s-btn-inline" });
		$.CreatePanel("Label", btnDef, "", { text: "Use Defaults" });
		btnDef.SetPanelEvent("onactivate", function () {
			sfx(SND_NAV);
			openDefaultsModal();
		});

		$.CreatePanel("Label", bar, "", {
			class: "kb-hint",
			text: "Double-click an action or click Edit Key to rebind."
		});
	}

	function renderControllerTab() {
		var padBinds = computePadBinds();

		var stage = $.CreatePanel("Panel", bodyEl, "", { class: "pad-stage" });
		var leftCol = $.CreatePanel("Panel", stage, "", { class: "pad-col" });
		var artWrap = $.CreatePanel("Panel", stage, "", { class: "pad-art-wrap" });
		var rightCol = $.CreatePanel("Panel", stage, "", { class: "pad-col" });

		$.CreatePanel("Image", artWrap, "", {
			class: "pad-art",
			src: "file://{game}/data/web/settings/controller-xboxone.png",
			scaling: "stretch"
		});

		function populateCallouts(col, list) {
			for (var i = 0; i < list.length; i++) {
				(function (entry) {
					var rawCmd = padBinds[entry.key] || "";
					var cmd = rawCmd.toLowerCase() === "pad_unassigned" ? "" : rawCmd;
					var actLabel = cmd ? labelForCommand(cmd) : "Unbound";
					var row = $.CreatePanel("Button", col, "", { class: "pad-callout" });
					$.CreatePanel("Label", row, "", { class: "pad-btn-tag", text: entry.tag });
					$.CreatePanel("Label", row, "", {
						class: cmd ? "pad-btn-act" : "pad-btn-act is-unbound",
						text: actLabel
					});
					row.SetPanelEvent("onactivate", function () {
						sfx(SND_NAV);
						openPadBindPicker(entry.key, entry.tag, cmd);
					});
				})(list[i]);
			}
		}

		populateCallouts(leftCol, PAD_LEFT);
		populateCallouts(rightCol, PAD_RIGHT);

		addSection(bodyEl, "Sticks & Look", true);
		addToggle(bodyEl, "Enable Controller Sticks", getBool("joy_enable"), !cvarExists("joy_enable"),
			function (v) { setCvar("joy_enable", v ? "1" : "0"); });
		addToggle(bodyEl, "Invert Right Stick Look (Y-Axis)", getBool("joy_invert"), !cvarExists("joy_invert"),
			function (v) { setCvar("joy_invert", v ? "1" : "0"); });

		addSliderRow(bodyEl, "Horizontal Turn Speed", 60, 600, 10, getNum("joy_yawspeed", 220),
			function (v) { return Math.round(v) + "°/s"; }, !cvarExists("joy_yawspeed"),
			function (v) { setCvar("joy_yawspeed", Math.round(v)); });
		addSliderRow(bodyEl, "Vertical Look Speed", 40, 400, 10, getNum("joy_pitchspeed", 160),
			function (v) { return Math.round(v) + "°/s"; }, !cvarExists("joy_pitchspeed"),
			function (v) { setCvar("joy_pitchspeed", Math.round(v)); });
		addSliderRow(bodyEl, "Stick Dead Zone", 0.0, 0.5, 0.02, getNum("joy_deadzone", 0.2),
			function (v) { return Math.round(v * 100) + "%"; }, !cvarExists("joy_deadzone"),
			function (v) { setCvar("joy_deadzone", v.toFixed(2)); });
		addSelectRow(bodyEl, "Look Response Curve", [
			{ label: "Linear (1.0)", value: "1" },
			{ label: "Low (1.5)", value: "1.5" },
			{ label: "Normal (2.0)", value: "2" },
			{ label: "High (3.0)", value: "3" }
		], getCvar("joy_curve") || "2", !cvarExists("joy_curve"),
			function (v) { setCvar("joy_curve", v); });
		addSliderRow(bodyEl, "Movement Scale", 0.2, 1.0, 0.05, getNum("joy_movescale", 1.0),
			function (v) { return Math.round(v * 100) + "%"; }, !cvarExists("joy_movescale"),
			function (v) { setCvar("joy_movescale", v.toFixed(2)); });
		if (cvarExists("joy_rumble")) {
			addSliderRow(bodyEl, "Vibration Strength", 0.0, 1.0, 0.05, getNum("joy_rumble", 1.0),
				function (v) { return Math.round(v * 100) + "%"; }, false,
				function (v) { setCvar("joy_rumble", v.toFixed(2)); });
		}

		var actRow = $.CreatePanel("Panel", bodyEl, "", { class: "pad-actions-row" });
		var resetPadBtn = $.CreatePanel("Button", actRow, "", { class: "s-btn s-btn-inline" });
		$.CreatePanel("Label", resetPadBtn, "", { text: "Restore Pad Defaults" });
		resetPadBtn.SetPanelEvent("onactivate", function () {
			sfx(SND_OK);
			fte_query("settings_paddefaults");
			/* Drop any staged GP_ overrides and refresh on next frame after cbuf runs */
			var pkeys = Object.keys(pendingBinds);
			for (var i = 0; i < pkeys.length; i++) {
				if (pkeys[i].indexOf("GP_") === 0)
					delete pendingBinds[pkeys[i]];
			}
			$.Schedule(0.05, function () {
				loadSnapshot();
				renderActiveTab();
				setStatus("Restored default controller button layout.", "accent");
			});
		});
	}

	function openPadBindPicker(padKey, tag, currentCmd) {
		var opts = [{ label: "(Unbound)", value: "" }];
		var acts = (snapshot && snapshot.actions) || [];
		for (var i = 0; i < acts.length; i++) {
			if (!acts[i].heading && acts[i].cmd)
				opts.push({ label: acts[i].label, value: acts[i].cmd });
		}
		openSelectPopup("Bind " + tag + " (" + padKey + ")", opts, currentCmd, function (opt) {
			stageKeyBind(padKey, opt.value);
			renderActiveTab();
		});
	}

	function renderMouseTab() {
		addSection(bodyEl, "Pointer", true);
		addSliderRow(bodyEl, "Mouse Sensitivity", 0.5, 20.0, 0.1, getNum("sensitivity", 3.0),
			function (v) { return v.toFixed(1); }, !cvarExists("sensitivity"),
			function (v) { setCvar("sensitivity", v.toFixed(2)); });

		var pitch = getNum("m_pitch", 0.022);
		var pitchMag = Math.abs(pitch) || 0.022;
		addToggle(bodyEl, "Reverse Mouse (Invert Y-Axis)", pitch < 0, !cvarExists("m_pitch"),
			function (inv) { setCvar("m_pitch", (inv ? -pitchMag : pitchMag).toFixed(4)); });

		addToggle(bodyEl, "Mouse Filter (Smoothing)", getBool("m_filter"), !cvarExists("m_filter"),
			function (v) { setCvar("m_filter", v ? "1" : "0"); });

		if (cvarExists("in_rawinput")) {
			addToggle(bodyEl, "Raw Mouse Input", getBool("in_rawinput"), false,
				function (v) { setCvar("in_rawinput", v ? "1" : "0"); });
		}
		if (cvarExists("m_accel")) {
			addSliderRow(bodyEl, "Mouse Acceleration", 0.0, 2.0, 0.05, getNum("m_accel", 0.0),
				function (v) { return v.toFixed(2); }, false,
				function (v) { setCvar("m_accel", v.toFixed(2)); });
		}

		addSection(bodyEl, "Movement", false);
		addToggle(bodyEl, "Always Run", getBool("cl_run"), !cvarExists("cl_run"),
			function (v) { setCvar("cl_run", v ? "1" : "0"); });
	}

	function renderAudioTab() {
		addSection(bodyEl, "Volume", true);
		addSliderRow(bodyEl, "Sound Effects Volume", 0.0, 1.0, 0.02, getNum("volume", 0.7),
			function (v) { return Math.round(v * 100) + "%"; }, !cvarExists("volume"),
			function (v) { setCvar("volume", v.toFixed(2)); });

		addSliderRow(bodyEl, "Music Volume", 0.0, 1.0, 0.02, getNum("bgmvolume", 0.5),
			function (v) { return Math.round(v * 100) + "%"; }, !cvarExists("bgmvolume"),
			function (v) { setCvar("bgmvolume", v.toFixed(2)); });

		addSliderRow(bodyEl, "Room DSP Effects", 0.0, 2.0, 0.05, getNum("dsp_volume", 1.0),
			function (v) { return Math.round(v * 100) + "%"; }, !cvarExists("dsp_volume"),
			function (v) { setCvar("dsp_volume", v.toFixed(2)); });
	}

	function renderVideoTab() {
		addSection(bodyEl, "Display", true);

		addSelectRow(bodyEl, "Display Mode", [
			{ label: "Windowed", value: "0" },
			{ label: "Fullscreen", value: "1" },
			{ label: "Borderless Window", value: "2" }
		], getCvar("vid_fullscreen") || "0", !cvarExists("vid_fullscreen"),
			function (v) { setCvar("vid_fullscreen", v); });

		var curW = Math.round(getNum("vid_width", 1280));
		var curH = Math.round(getNum("vid_height", 720));
		var curRes = curW + "x" + curH;
		var resOpts = [];
		var foundCur = false;
		for (var i = 0; i < RESOLUTIONS.length; i++) {
			if (RESOLUTIONS[i] === curRes) foundCur = true;
			resOpts.push({ label: RESOLUTIONS[i].replace("x", " × "), value: RESOLUTIONS[i] });
		}
		if (!foundCur && curW > 0 && curH > 0)
			resOpts.unshift({ label: curW + " × " + curH + " (Current)", value: curRes });

		addSelectRow(bodyEl, "Resolution", resOpts, curRes,
			!cvarExists("vid_width") || !cvarExists("vid_height"),
			function (val) {
				var parts = val.split("x");
				if (parts.length === 2) {
					setCvar("vid_width", parts[0]);
					setCvar("vid_height", parts[1]);
				}
			});

		addSelectRow(bodyEl, "Vertical Sync", [
			{ label: "Disabled", value: "0" },
			{ label: "Enabled", value: "1" }
		], getBool("vid_vsync") ? "1" : "0", !cvarExists("vid_vsync"),
			function (v) { setCvar("vid_vsync", v); });

		addSelectRow(bodyEl, "Frame Rate Limit", [
			{ label: "Unlimited", value: "0" },
			{ label: "60 FPS", value: "60" },
			{ label: "120 FPS", value: "120" },
			{ label: "144 FPS", value: "144" },
			{ label: "240 FPS", value: "240" },
			{ label: "300 FPS", value: "300" }
		], getCvar("cl_maxfps") || "0", !cvarExists("cl_maxfps"),
			function (v) { setCvar("cl_maxfps", v); });

		addSection(bodyEl, "Rendering", false);

		var curTex = getCvar("gl_texturemode") || "linear";
		var normTex = curTex;
		if (curTex.toLowerCase() === "linear") normTex = "GL_LINEAR_MIPMAP_LINEAR";
		else if (curTex.toLowerCase() === "nearest") normTex = "GL_NEAREST";

		addSelectRow(bodyEl, "Texture Filtering", [
			{ label: "Trilinear", value: "GL_LINEAR_MIPMAP_LINEAR" },
			{ label: "Bilinear", value: "GL_LINEAR_MIPMAP_NEAREST" },
			{ label: "Nearest (Retro)", value: "GL_NEAREST" }
		], normTex, !cvarExists("gl_texturemode"),
			function (v) { setCvar("gl_texturemode", v); });

		addSliderRow(bodyEl, "Field of View", 70, 130, 1, getNum("fov", 90),
			function (v) { return Math.round(v) + "°"; }, !cvarExists("fov"),
			function (v) { setCvar("fov", Math.round(v)); });

		if (cvarExists("vid_gamma")) {
			addSliderRow(bodyEl, "Gamma", 0.5, 2.0, 0.05, getNum("vid_gamma", 1.0),
				function (v) { return v.toFixed(2); }, false,
				function (v) { setCvar("vid_gamma", v.toFixed(2)); });
		}

		addSliderRow(bodyEl, "Brightness", 0.0, 1.0, 0.05, getNum("vid_brightness", 0.0),
			function (v) { return Math.round(v * 100) + "%"; }, !cvarExists("vid_brightness"),
			function (v) { setCvar("vid_brightness", v.toFixed(2)); });

		if (cvarExists("r_pixelated_sharp")) {
			addToggle(bodyEl, "Sharp Bilinear Pixelated UI", getBool("r_pixelated_sharp"), false,
				function (v) { setCvar("r_pixelated_sharp", v ? "1" : "0"); });
		}

		$.CreatePanel("Label", bodyEl, "", {
			class: "s-note",
			text: "Display mode and resolution changes ask for confirmation and auto-revert after 15 seconds if unconfirmed."
		});
	}

	function renderVoiceTab() {
		addSection(bodyEl, "Voice Communication", true);

		addSelectRow(bodyEl, "Transmit Mode", [
			{ label: "Push to Talk (+voip)", value: "0" },
			{ label: "Voice Activated", value: "1" },
			{ label: "Always Open", value: "2" }
		], getCvar("cl_voip_send") || "0", !cvarExists("cl_voip_send"),
			function (v) { setCvar("cl_voip_send", v); });

		addSliderRow(bodyEl, "Voice Receive Volume", 0.0, 2.0, 0.05, getNum("cl_voip_play", 1.0),
			function (v) { return Math.round(v * 100) + "%"; }, !cvarExists("cl_voip_play"),
			function (v) {
				setCvar("cl_voip_play", v.toFixed(2));
				if (micActive) fte_query("settings_miclevel:" + v.toFixed(2) + ":");
			});

		addSliderRow(bodyEl, "Microphone Boost", 0.5, 8.0, 0.25, getNum("cl_voip_micamp", 2.0),
			function (v) { return v.toFixed(2) + "x"; }, !cvarExists("cl_voip_micamp"),
			function (v) {
				setCvar("cl_voip_micamp", v.toFixed(2));
				if (micActive) fte_query("settings_miclevel::" + v.toFixed(2));
			});

		addSliderRow(bodyEl, "Game Volume While Talking", 0.0, 1.0, 0.05, getNum("cl_voip_ducking", 0.5),
			function (v) { return Math.round(v * 100) + "%"; }, !cvarExists("cl_voip_ducking"),
			function (v) { setCvar("cl_voip_ducking", v.toFixed(2)); });

		addSliderRow(bodyEl, "Voice Activation Threshold", 0, 50, 1, getNum("cl_voip_vad_threshhold", 15),
			function (v) { return String(Math.round(v)); }, !cvarExists("cl_voip_vad_threshhold"),
			function (v) { setCvar("cl_voip_vad_threshhold", Math.round(v)); });

		addToggle(bodyEl, "Microphone Noise Filter", getBool("cl_voip_noisefilter"), !cvarExists("cl_voip_noisefilter"),
			function (v) { setCvar("cl_voip_noisefilter", v ? "1" : "0"); });

		addToggle(bodyEl, "Automatic Gain Control", getBool("cl_voip_autogain"), !cvarExists("cl_voip_autogain"),
			function (v) { setCvar("cl_voip_autogain", v ? "1" : "0"); });

		addSection(bodyEl, "Hardware Test", false);
		var testRow = $.CreatePanel("Panel", bodyEl, "", { class: "s-row" });
		var micBtn = $.CreatePanel("Button", testRow, "", {
			class: micActive ? "s-btn s-btn-active s-btn-inline" : "s-btn s-btn-inline"
		});
		var micLbl = $.CreatePanel("Label", micBtn, "", {
			text: micActive ? "Stop Microphone Test" : "Test Microphone"
		});
		micBtn.SetPanelEvent("onactivate", function () {
			micActive = !micActive;
			fte_query("settings_mic:" + (micActive ? "1" : "0"));
			micBtn.SetHasClass("s-btn-active", micActive);
			micLbl.text = micActive ? "Stop Microphone Test" : "Test Microphone";
			sfx(micActive ? SND_OK : SND_BACK);
			if (micActive)
				setStatus("Microphone loopback active — speak to test levels.", "accent");
			else
				updateDirtyUI();
		});
	}

	function renderMultiplayerTab() {
		addSection(bodyEl, "Player Identity", true);
		addTextRow(bodyEl, "Player Name", getCvar("name"), !cvarExists("name"),
			function (v) { setCvar("name", v); });

		addColorRow(bodyEl, "Primary Color (Upper)", "topcolor", !cvarExists("topcolor"));
		addColorRow(bodyEl, "Secondary Color (Lower)", "bottomcolor", !cvarExists("bottomcolor"));
		addSliderRow(bodyEl, "Hero Color Tint", 0.0, 1.0, 0.05, getNum("cg_playerColorTint", 0.5),
			function (v) { return Math.round(v * 100) + "%"; }, !cvarExists("cg_playerColorTint"),
			function (v) { setCvar("cg_playerColorTint", v.toFixed(2)); });

		addSection(bodyEl, "Spraypaint Image (impulse 201)", false);
		var sprayList = (spraysData && spraysData.sprays) || [];
		var curSpray = getSpray();
		var sprayOpts = [{ label: "(None)", value: "" }];
		var curBytes = 0;
		for (var i = 0; i < sprayList.length; i++) {
			var spPath = sprayList[i][0];
			var spSize = sprayList[i][1];
			var shortName = spPath.replace(/^logos\//i, "");
			sprayOpts.push({ label: shortName + " (" + (spSize / 1024).toFixed(1) + " KB)", value: spPath });
			if (spPath.toLowerCase() === curSpray.toLowerCase())
				curBytes = spSize;
		}

		var sprayBox = $.CreatePanel("Panel", bodyEl, "", { class: "spray-box" });
		var previewFrame = $.CreatePanel("Panel", sprayBox, "", { class: "spray-preview-frame" });
		var previewImg = $.CreatePanel("Image", previewFrame, "", {
			class: curSpray ? "spray-preview-img" : "spray-preview-img hidden",
			scaling: "stretch-to-fit-preserve-aspect"
		});
		if (curSpray)
			previewImg.SetImage("file://{game}/" + curSpray);
		var previewEmpty = $.CreatePanel("Label", previewFrame, "", {
			class: curSpray ? "spray-empty-lbl hidden" : "spray-empty-lbl",
			text: "No Spray"
		});

		var sprayControls = $.CreatePanel("Panel", sprayBox, "", { class: "spray-controls" });
		var sprayBtn = $.CreatePanel("Button", sprayControls, "", { class: "s-select-btn" });
		var sprayBtnTxt = $.CreatePanel("Label", sprayBtn, "", {
			class: "s-select-text",
			text: curSpray ? curSpray.replace(/^logos\//i, "") : "(None)"
		});
		$.CreatePanel("Label", sprayBtn, "", { class: "s-select-arrow", text: "▼" });

		var sprayMeta = $.CreatePanel("Label", sprayControls, "", {
			class: "spray-meta",
			text: curSpray
				? (curBytes ? (curBytes / 1024).toFixed(1) + " KB / 7.5 KB limit" : curSpray)
				: (sprayList.length ? sprayList.length + " spray image(s) available in logos/" : "No valid images (<= 7.5 KB) found in logos/")
		});

		sprayBtn.SetPanelEvent("onactivate", function () {
			sfx(SND_NAV);
			openSelectPopup("Select Spray Image", sprayOpts, getSpray(), function (opt) {
				setSpray(opt.value);
				sprayBtnTxt.text = opt.value ? opt.value.replace(/^logos\//i, "") : "(None)";
				if (opt.value) {
					previewImg.SetImage("file://{game}/" + opt.value);
					previewImg.SetHasClass("hidden", false);
					previewEmpty.SetHasClass("hidden", true);
					sprayMeta.text = opt.label;
				} else {
					previewImg.SetHasClass("hidden", true);
					previewEmpty.SetHasClass("hidden", false);
					sprayMeta.text = "No spray selected.";
				}
			});
		});

		addSection(bodyEl, "Crosshair", false);
		addSelectRow(bodyEl, "Crosshair Appearance", [
			{ label: "Off", value: "0" },
			{ label: "Plus", value: "1" },
			{ label: "Open Plus", value: "2" },
			{ label: "Dot", value: "3" },
			{ label: "Open Plus & Dot", value: "4" },
			{ label: "Ring", value: "5" },
			{ label: "Corners", value: "6" }
		], getCvar("crosshair") || "1", !cvarExists("crosshair"),
			function (v) { setCvar("crosshair", v); });

		addSliderRow(bodyEl, "Crosshair Size", 2, 32, 1, getNum("crosshairsize", 8),
			function (v) { return Math.round(v) + " px"; }, !cvarExists("crosshairsize"),
			function (v) { setCvar("crosshairsize", Math.round(v)); });

		addSliderRow(bodyEl, "Crosshair Opacity", 0.0, 1.0, 0.05, getNum("crosshairalpha", 1.0),
			function (v) { return Math.round(v * 100) + "%"; }, !cvarExists("crosshairalpha"),
			function (v) { setCvar("crosshairalpha", v.toFixed(2)); });

		addColorRow(bodyEl, "Crosshair Color", "crosshaircolor", !cvarExists("crosshaircolor"));

		var advRow = $.CreatePanel("Panel", bodyEl, "", { class: "pad-actions-row" });
		var advBtn = $.CreatePanel("Button", advRow, "", { class: "s-btn s-btn-inline" });
		$.CreatePanel("Label", advBtn, "", { text: "Advanced…" });
		advBtn.SetPanelEvent("onactivate", function () {
			sfx(SND_NAV);
			openAdvancedModal();
		});
	}

	/* --- Tab Switching ------------------------------------------------------ */

	var tabPanels = {};

	function buildTabs() {
		tabsEl.RemoveAndDeleteChildren();
		tabPanels = {};
		for (var i = 0; i < TABS.length; i++) {
			(function (t) {
				var btn = $.CreatePanel("Button", tabsEl, "Tab_" + t.id, {
					class: t.id === activeTab ? "tab-btn is-active" : "tab-btn"
				});
				$.CreatePanel("Label", btn, "", { text: t.label });
				btn.SetPanelEvent("onactivate", function () {
					if (activeTab === t.id) return;
					sfx(SND_NAV);
					selectTab(t.id);
				});
				tabPanels[t.id] = btn;
			})(TABS[i]);
		}
	}

	function selectTab(id) {
		activeTab = id;
		for (var i = 0; i < TABS.length; i++) {
			var tid = TABS[i].id;
			if (tabPanels[tid])
				tabPanels[tid].SetHasClass("is-active", tid === activeTab);
		}
		renderActiveTab();
	}

	function stepTab(dir) {
		var idx = 0;
		for (var i = 0; i < TABS.length; i++)
			if (TABS[i].id === activeTab) idx = i;
		var next = (idx + dir + TABS.length) % TABS.length;
		sfx(SND_NAV);
		selectTab(TABS[next].id);
	}

	function renderActiveTab() {
		bodyEl.RemoveAndDeleteChildren();
		bodyEl.ScrollToTop();
		if (activeTab === "keyboard") renderKeyboardTab();
		else if (activeTab === "controller") renderControllerTab();
		else if (activeTab === "mouse") renderMouseTab();
		else if (activeTab === "audio") renderAudioTab();
		else if (activeTab === "video") renderVideoTab();
		else if (activeTab === "voice") renderVoiceTab();
		else if (activeTab === "multiplayer") renderMultiplayerTab();
	}

	/* --- Wire Chrome & Input ------------------------------------------------ */

	btnOk.SetPanelEvent("onactivate", function () {
		sfx(SND_OK);
		applyStaged(true);
	});

	btnApply.SetPanelEvent("onactivate", function () {
		if (!isDirty()) return;
		sfx(SND_OK);
		applyStaged(false);
	});

	btnCancel.SetPanelEvent("onactivate", function () {
		sfx(SND_BACK);
		closeSettings();
	});

	btnClose.SetPanelEvent("onactivate", function () {
		sfx(SND_BACK);
		closeSettings();
	});

	modalCloseBtn.SetPanelEvent("onactivate", function () {
		if (modalKind === "video") {
			sfx(SND_BACK);
			closeAfterVideo = false;
			fte_query("settings_video:revert");
		}
		sfx(SND_BACK);
		closeModal();
	});

	popupBackdrop.SetPanelEvent("onactivate", function () {
		sfx(SND_BACK);
		closePopup();
	});

	Bulwark.On("key", function (ev) {
		if (!ev || !ev.down) return;
		var k = ev.key || "";
		var bind = (ev.bind || "").toUpperCase();

		if (k === "Escape" || bind === "ESCAPE" || bind === "GP_B") {
			if (modalKind === "capture") return; /* engine capture handles Escape */
			if (modalKind === "video") {
				sfx(SND_BACK);
				closeAfterVideo = false;
				fte_query("settings_video:revert");
				closeModal();
				loadSnapshot();
				renderActiveTab();
				return;
			}
			if (modalKind) {
				sfx(SND_BACK);
				closeModal();
				return;
			}
			if (popupOpen) {
				sfx(SND_BACK);
				closePopup();
				return;
			}
			sfx(SND_BACK);
			closeSettings();
			return;
		}

		if (modalKind || popupOpen)
			return;

		if (k === "PageUp" || bind === "PGUP" || bind === "GP_LSHOULDER") {
			stepTab(-1);
		} else if (k === "PageDown" || bind === "PGDN" || bind === "GP_RSHOULDER") {
			stepTab(1);
		}
	});

	/* Expose tab switch hook for automated UI verification */
	globalThis.__settingsSelectTab = function (id) {
		selectTab(id);
	};

	/* --- Boot --------------------------------------------------------------- */
	loadSnapshot();
	buildTabs();
	renderActiveTab();
	updateDirtyUI();

	if (snapshot && snapshot.video && snapshot.video.pending)
		openVideoConfirmModal(snapshot.video.seconds || 15);
})();

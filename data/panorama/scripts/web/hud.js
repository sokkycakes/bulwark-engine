// Panorama port of Stiletto's data/web/hud/app.js. The state handling, the
// bridge polling (gethud, falling back to getstats, plus cvar:/get_cvar for
// Drive, clip, reserve, reload and cooldowns) and the health shake follow the
// original; drawing is replaced by setting labels, classes and transforms on
// the panels of hud.xml, and only when a value changes.
'use strict';

var StilettoHud = (function ()
{
	var ASSETS = window.HUD_ASSETS || {};
	var DESIGN_HEIGHT = 1080;

	var HudState = {
		matchTimeSeconds: 0,
		playerOne: { name: 'P1', score: 0 },
		playerTwo: { name: 'P2', score: 0 },
		ammoCurrent: 0,
		ammoMax: 0,
		health: 100,
		healthMax: 100,
		healthVisualState: 'normal',
		resource: 0,
		resourceMax: 100,
		resourceCount: 0,
		resourceAtMax: false,
		resourceType: 'ex',
		grabStacks: -1,         // ArchStiletto's grab stacks, -1 for anyone else
		hero: '',
		abilityCharges: 3,
		abilityChargeMax: 3,
		abilityCooldown: 0,
		abilityStored: 0,
		reloadSeconds: 0,
		knifeCooldown: 0,       // Vagrant's shared knife cooldown, seconds left
		speed: 0,
		cooldowns: [],
		// arena state (app.js HudState): Duel warmup, the countdown, the
		// Archstiletto boss header, Freeze Tag and the header's player marks
		duelWarmup: false,
		countdown: 0,
		countdownStep: 1,
		countdownOnly: false,
		archstiletto: false,
		archPhase: 'WARMUP',
		bossHealth: 0,
		bossHealthMax: 100,
		bossTimeRemaining: 0,
		captureOpen: false,
		captureProgress: 0,
		captureSide: 0,
		captureContested: false,
		challengersAlive: 0,
		bossInstall: 0,
		bossInstallMode: 0,
		bossInstallTime: 0,
		bossRage: 0,
		bossRageMax: 100,
		freezeTag: false,
		frozen: false,
		thawPercent: 0,
		freezeSuddenDeath: false,
		// the objective header: the game mode, whether it runs a clock, and
		// each side's competitors for the 2v2 group (lead first)
		mode: '',
		hasTimer: true,
		teams: [[], []]
	};

	// which objective header group a mode shows (Figma objectiveHudv3); a
	// mode not listed shows only the clock, and nothing without a time limit
	var HEADER_LAYOUTS = { duel: '1v1', freezetag: '2v2' };

	// what the cluster's ammo slot shows per hero; anyone not listed counts
	// the rounds in the clip (Figma ammoCounter)
	var AMMO_MODES = { archstiletto: 'none', archstiletto_boss: 'none', juliet: 'charge', vagrant: 'cooldown' };
	HudState.playerOne.gaugeValue = 0; HudState.playerOne.gaugeMax = 100; HudState.playerOne.health = 4; HudState.playerOne.healthMax = 4;
	HudState.playerTwo.gaugeValue = 0; HudState.playerTwo.gaugeMax = 100; HudState.playerTwo.health = 4; HudState.playerTwo.healthMax = 4;

	// Godot hp.gd: shake_intensity 10, shake_duration 0.5; red while the timer is above 80%
	var HP_SHAKE_INTENSITY = 10;
	var HP_SHAKE_DURATION = 0.5;
	var hpShakeTimer = 0;
	var hpShakeOx = 0;
	var hpShakeOy = 0;
	var hpShakeFlashRed = false;
	var hpLowPulseBucket = 0;
	var prevHudHealth = null;
	var lastTick = 0;

	function startHpShake()
	{
		hpShakeTimer = HP_SHAKE_DURATION;
	}

	function updateHpShake(now)
	{
		var phase = (Math.sin((now / 1000) * Math.PI * 2) + 1) * 0.5;
		hpLowPulseBucket = Math.round(phase * 4);
		if (!lastTick)
			lastTick = now;
		var dt = Math.min(0.1, (now - lastTick) / 1000);
		lastTick = now;
		if (hpShakeTimer > 0)
			hpShakeTimer -= dt;
		if (hpShakeTimer <= 0)
		{
			hpShakeTimer = 0;
			hpShakeOx = 0;
			hpShakeOy = 0;
			hpShakeFlashRed = false;
			return;
		}
		var intensity = HP_SHAKE_INTENSITY * hpShakeTimer / HP_SHAKE_DURATION;
		hpShakeOx = (Math.random() * 2 - 1) * intensity;
		hpShakeOy = (Math.random() * 2 - 1) * intensity;
		hpShakeFlashRed = hpShakeTimer > HP_SHAKE_DURATION * 0.8;
	}

	// --- warning pulses (Figma revision123126) ---
	// Low HP: a steady 1 Hz glow (the same phase as the heart's red pulse).
	// Ammo / ability: Halo 3's double flash when the player tries to use
	// one that isn't available, on the press of the key bound to it.
	var WARN_STEADY_MIN = 0.25;
	var WARN_DOUBLE_PULSE = 0.25;   // seconds per flash, two flashes
	var warnSteady = 0;             // 0..1, the low-HP glow this frame
	var warnFlash = { ammo: -1, ability: -1 };   // start time (ms) or -1
	var heldBind = { ammo: false, ability: false };

	function updateWarnPulse(now)
	{
		var phase = (Math.sin((now / 1000) * Math.PI * 2) + 1) * 0.5;
		warnSteady = WARN_STEADY_MIN + (1 - WARN_STEADY_MIN) * phase;
	}

	// 0 when idle, else the double flash's opacity
	function flashLevel(which, now)
	{
		var start = warnFlash[which];
		if (start < 0)
			return 0;
		var t = (now - start) / 1000;
		if (t >= WARN_DOUBLE_PULSE * 2)
		{
			warnFlash[which] = -1;
			return 0;
		}
		return Math.sin(Math.PI * (t % WARN_DOUBLE_PULSE) / WARN_DOUBLE_PULSE);
	}

	function bindDown(cmd)
	{
		return fteQuery('binddown:' + cmd) === '1';
	}

	// a press of the bound key while the thing is unavailable starts a flash
	function watchAttempt(which, cmd, unavailable, now)
	{
		var down = bindDown(cmd);
		if (down && !heldBind[which] && unavailable && warnFlash[which] < 0)
			warnFlash[which] = now;
		heldBind[which] = down;
	}

	// --- engine bridge (as the original) ---

	function fteQuery(cmd)
	{
		if (typeof fte_query !== 'function')
			return null;
		try { return fte_query(cmd); } catch (e) { return null; }
	}

	function cvarNum(name, fallback)
	{
		var raw = fteQuery('cvar:' + name);
		if (raw === '' || raw == null)
			raw = fteQuery('get_cvar ' + name);
		var n = parseFloat(raw);
		return isNaN(n) ? fallback : n;
	}

	function queryHud()
	{
		var raw = fteQuery('gethud');
		if (!raw)
		{
			raw = fteQuery('getstats');
			if (!raw)
				return null;
			try
			{
				var stats = JSON.parse(raw);
				return { health: typeof stats[0] === 'number' ? stats[0] : 100, ammo: typeof stats[3] === 'number' ? stats[3] : 0, ammoCurrent: 0, ammoMax: 0, timer: '00:00', speed: 0, charges: 0, scoreLeft: 0, scoreRight: 0, player1: '', player2: '' };
			}
			catch (e) { return null; }
		}
		try { return JSON.parse(raw); } catch (e) { return null; }
	}

	function applyHudData(data)
	{
		if (!data)
			return;
		HudState.duelWarmup = data.duelWarmup === true;
		if (typeof data.health === 'number')
		{
			if (prevHudHealth != null && data.health < prevHudHealth)
				startHpShake();
			HudState.health = data.health;
			prevHudHealth = data.health;
		}
		if (typeof data.healthMax === 'number') HudState.healthMax = Math.max(1, data.healthMax);
		if (typeof data.ammoCurrent === 'number') HudState.ammoCurrent = Math.max(0, Math.round(data.ammoCurrent));
		if (typeof data.ammoMax === 'number') HudState.ammoMax = Math.max(0, Math.round(data.ammoMax));
		else if (typeof data.ammo === 'number') HudState.ammoMax = Math.max(0, Math.round(data.ammo));
		if (typeof data.charges === 'number') HudState.abilityCharges = Math.max(0, Math.min(HudState.abilityChargeMax, Math.round(data.charges)));
		if (data.timer)
		{
			var parts = String(data.timer).split(':');
			HudState.matchTimeSeconds = parseInt(parts[0]) * 60 + parseInt(parts[1]);
		}
		if (typeof data.speed === 'number') HudState.speed = data.speed;
		if (data.scoreLeft != null) HudState.playerOne.score = data.scoreLeft;
		if (data.scoreRight != null) HudState.playerTwo.score = data.scoreRight;
		if (typeof data.resource === 'number' && typeof data.resourceMax === 'number')
		{
			HudState.resourceType = data.groove === 0 ? 'drive' : (data.groove === 2 ? 'rage' : 'ex');
			HudState.resourceMax = Math.max(1, data.resourceMax);
			HudState.resource = Math.max(0, Math.min(HudState.resourceMax, data.resource));
			HudState.resourceAtMax = data.resourceMax > 0 && HudState.resource >= HudState.resourceMax - 0.0001;
			HudState.resourceCount = HudState.resourceAtMax ? 1 : 0;
		}
		else if (typeof data.exLevel === 'number')
		{
			var exMax = typeof data.exMax === 'number' && data.exMax > 0 ? data.exMax : 100;
			HudState.resourceMax = exMax;
			HudState.resource = Math.max(0, Math.min(exMax, data.exLevel));
			HudState.resourceAtMax = HudState.resource >= exMax - 0.0001;
			HudState.resourceCount = HudState.resourceAtMax ? 1 : 0;
		}
		if (data.reload != null) HudState.reloadSeconds = Math.max(0, Number(data.reload) || 0);
		if (data.player1 != null) HudState.playerOne.name = data.player1;
		if (data.player2 != null) HudState.playerTwo.name = data.player2;
		var hpRound = Math.round(HudState.health);
		if (hpRound <= 0) HudState.healthVisualState = 'dead';
		else if (hpRound === 1) HudState.healthVisualState = 'low';
		else HudState.healthVisualState = 'normal';
	}

	// app.js applyArenaHudData, plus the Freeze Tag fields refreshState takes
	function applyArenaData(arena)
	{
		var countdown = arena && arena.active ? Math.max(0, Math.round(Number(arena.countdown) || 0)) : 0;
		if (countdown !== HudState.countdown)
		{
			HudState.countdown = countdown;
			countdownStartedAt = -1;
		}
		HudState.countdownStep = Math.max(0.05, Number(arena && arena.countdownStep) || 1);
		// only the client game's push sets this lane; polling keeps its choice
		if (arena && typeof arena.countdownOnly === 'boolean')
			HudState.countdownOnly = arena.countdownOnly;
		HudState.archstiletto = !!(arena && arena.active && arena.mode === 'archstiletto');
		HudState.archPhase = HudState.archstiletto ? arena.phase : 'WARMUP';
		var boss = HudState.archstiletto && arena.boss ? arena.boss : {};
		HudState.bossHealth = Math.max(0, Number(boss.health) || 0);
		HudState.bossHealthMax = Math.max(1, Number(boss.maxHealth) || 100);
		HudState.challengersAlive = Math.max(0, Math.round(Number(boss.challengersAlive) || 0));
		HudState.bossTimeRemaining = Math.max(0, Number(boss.timeRemaining) || 0);
		HudState.captureOpen = !!Number(boss.captureOpen);
		HudState.captureProgress = Number(boss.captureProgress) || 0;
		HudState.captureSide = Number(boss.captureSide) || 0;
		HudState.captureContested = !!Number(boss.captureContested);
		HudState.bossInstall = Math.max(0, Math.round(Number(boss.install) || 0));
		HudState.bossInstallMode = Math.max(0, Math.round(Number(boss.installMode) || 0));
		HudState.bossInstallTime = Math.max(0, Number(boss.installTime) || 0);
		HudState.bossRageMax = Math.max(1, Number(boss.rageMax) || 100);
		HudState.bossRage = Math.max(0, Math.min(HudState.bossRageMax, Number(boss.rage) || 0));
		var players = arena && arena.hudPlayers;
		if (players && players.length)
		{
			var targets = [HudState.playerOne, HudState.playerTwo];
			for (var p = 0; p < targets.length && p < players.length; p++)
			{
				var source = players[p];
				if (!source)
					continue;
				if (source.name != null && source.name !== '')
					targets[p].name = source.name;
				targets[p].gaugeMax = Math.max(1, Number(source.gaugeMax) || 1);
				targets[p].gaugeValue = Math.max(0, Math.min(targets[p].gaugeMax, Number(source.gaugeValue) || 0));
				targets[p].healthMax = Math.max(1, Number(source.healthMax) || 1);
				targets[p].health = Math.max(0, Math.min(targets[p].healthMax, Number(source.health) || 0));
			}
		}
		if (arena && typeof arena.mode === 'string')
			HudState.mode = arena.mode.toLowerCase();
		if (arena && typeof arena.hasTimer === 'boolean')
			HudState.hasTimer = arena.hasTimer;
		var teams = arena && arena.hudTeams;
		if (teams && teams.length === 2)
		{
			for (var tside = 0; tside < 2; tside++)
			{
				var list = teams[tside] || [];
				var dest = [];
				for (var tm = 0; tm < list.length && tm < 2; tm++)
				{
					var src = list[tm] || {};
					var gMax = Math.max(1, Number(src.gaugeMax) || 1);
					var hMax = Math.max(1, Number(src.healthMax) || 1);
					dest.push({
						name: src.name != null ? String(src.name) : '',
						gaugeMax: gMax,
						gaugeValue: Math.max(0, Math.min(gMax, Number(src.gaugeValue) || 0)),
						healthMax: hMax,
						health: Math.max(0, Math.min(hMax, Number(src.health) || 0))
					});
				}
				HudState.teams[tside] = dest;
			}
		}
		HudState.freezeTag = !!(arena && arena.active && arena.mode === 'freezetag');
		HudState.frozen = !!(HudState.freezeTag && arena.local && arena.local.frozen);
		HudState.thawPercent = HudState.freezeTag && arena.local ? Math.max(0, Math.min(100, Number(arena.local.thawPercent) || 0)) : 0;
		HudState.freezeSuddenDeath = !!(HudState.freezeTag && arena.phase === 'SUDDEN DEATH');

		var spawnedHero = arena && arena.local && arena.local.spawnedHero;
		if (typeof spawnedHero === 'string' && spawnedHero)
		{
			var nextHero = spawnedHero.toLowerCase().replace(/^hero_/, '');
			if (HudState.hero !== nextHero)
				HudState.abilityCooldown = 0;
			HudState.hero = nextHero;
			if (typeof arena.local.abilityCooldown === 'number')
				HudState.abilityCooldown = Math.max(0, arena.local.abilityCooldown);
			HudState.abilityStored = Math.max(0, Math.min(1, Number(arena.local.abilityStored) || 0));
		}
	}

	// the engine may push the same object instead of being polled
	window.WebCoreHud_Receive = function (data) { applyHudData(data); };
	window.WebCoreHud_ReceiveArena = function (arena) { applyArenaData(arena); };

	function refreshState()
	{
		applyHudData(queryHud());

		var arenaRaw = fteQuery('getarena');
		if (arenaRaw)
		{
			try { applyArenaData(JSON.parse(arenaRaw)); } catch (e) {}
		}

		var groove = cvarNum('webcore_hud_groove', -1);
		if (groove >= 0)
		{
			var isDrive = Math.round(groove) === 0;
			var resVal = cvarNum(isDrive ? 'webcore_hud_drive' : 'webcore_hud_ex', -1);
			var resMax = cvarNum(isDrive ? 'webcore_hud_drive_max' : 'webcore_hud_ex_max', -1);
			if (resVal >= 0 && resMax > 0)
			{
				HudState.resourceType = isDrive ? 'drive' : (Math.round(groove) === 2 ? 'rage' : 'ex');
				HudState.resourceMax = resMax;
				HudState.resource = Math.max(0, Math.min(resMax, resVal));
				HudState.resourceAtMax = HudState.resource >= resMax - 0.0001;
				HudState.resourceCount = HudState.resourceAtMax ? 1 : 0;
				// Drive: the charges left for the set (200 units each), no MAX
				if (isDrive)
				{
					HudState.resourceCount = Math.floor((HudState.resource + 0.0001) / 200);
					HudState.resourceAtMax = false;
				}
			}
		}

		HudState.grabStacks = Math.round(cvarNum('webcore_hud_grab_stacks', -1));

		var clip = cvarNum('webcore_hud_clip', -1);
		var reserve = cvarNum('webcore_hud_ammo_max', -1);
		if (clip >= 0) HudState.ammoCurrent = Math.round(clip);
		if (reserve >= 0) HudState.ammoMax = Math.round(reserve);

		HudState.reloadSeconds = Math.max(0, cvarNum('webcore_hud_reload', HudState.reloadSeconds));
		HudState.knifeCooldown = Math.max(0, cvarNum('webcore_hud_knife_cooldown', 0));

		HudState.cooldowns = [];
		for (var i = 0; i < 3; i++)
		{
			var cd = cvarNum('webcore_hud_cooldown_' + i, -1);
			if (cd >= 0)
				HudState.cooldowns.push({ value: cd, ready: cd <= 0 });
		}
	}

	// the old Drive Gauge texture: segment ends (its notches) in texture px,
	// and the width it is drawn at (hud.css .drive-gauge)
	var DRIVE_EDGES = [0, 182, 310, 417, 526, 674];
	var DRIVE_W = 404;

	// --- art: the page's own image pack (assets-data.js), as the canvas drew it ---

	// the file each pack entry was made from, if the pack is missing
	var ASSET_FILES = {
		hudring: 'hudring.png', timeIndicator: 'time_indicator.svg', hpFull: 'hp_vector.svg', hpLow: 'heart_brokenv2.svg',
		hpDead: 'hp_dead_vector.svg', exIndicator: 'ex_indicator.svg', abilityPip: 'abilitypip1.png',
		abilityChargesGeneric: 'abilityChargesGeneric.svg',
		union: 'union.svg', gaugeEmpty: 'gauge-empty.svg', gaugeFull: 'gauge-full.svg',
		circlesExt1: 'circles_ext1.svg', deployedCode: 'deployed_code.svg', deblur: 'deblur.svg',
		driveGauge: 'drive_gauge.png'
	};

	function loadArt(panel)
	{
		var key = panel.GetAttributeString('data-asset', '');
		if (key)
		{
			var packed = ASSETS[key] || ((key === 'gaugeEmpty' || key === 'gaugeFull') ? ASSETS.union : null);
			panel.SetImage(packed || 'file://{game}/data/web/hud/assets/' + ASSET_FILES[key]);
		}
		var kids = panel.Children();
		for (var i = 0; i < kids.length; i++)
			loadArt(kids[i]);
	}

	// The canvas scales everything by viewHeight / 1080: centred clusters stay
	// centred on the view, the resource panel stays on its left edge.
	function fitView()
	{
		if (typeof Bulwark === 'undefined' || !Bulwark.Height)
			return;
		var h = Bulwark.Height();
		if (!(h > 0) || shown.viewH === h)
			return;
		shown.viewH = h;
		var k = (h / DESIGN_HEIGHT).toFixed(4);
		var t = Math.abs(h - DESIGN_HEIGHT) < 0.5 ? 'none' : 'scale( ' + k + ', ' + k + ' )';
		el.Stage.style.transform = t;
		el.CountdownStage.style.transform = t;
		el.Left.style.transform = t;
	}

	// --- per-frame update: touch panels only when their value changes ---

	var el = {};
	var shown = {};

	function setText(key, value)
	{
		if (shown[key] === value)
			return;
		shown[key] = value;
		el[key].text = value;
	}

	function setClass(panel, key, cls, on)
	{
		if (shown[key] === on)
			return;
		shown[key] = on;
		panel.SetHasClass(cls, on);
	}

	// the arena countdown's pulse: app.js sampleMeleeCountdownCurve and
	// updateCountdownAnimation, over countdown-data.js
	var countdownStartedAt = -1;
	var countdownPose = [1, 1];

	function sampleCurve(keys, frame)
	{
		for (var i = 1; i < keys.length; i++)
		{
			var a = keys[i - 1], b = keys[i];
			if (frame < b[0])
			{
				if (a[2] === 1)
					return a[1];
				return a[1] + (b[1] - a[1]) * (frame - a[0]) / (b[0] - a[0]);
			}
		}
		return keys[keys.length - 1][1];
	}

	function updateCountdownAnimation(now)
	{
		countdownPose[0] = countdownPose[1] = 1;
		var motion = window.MELEE_COUNTDOWN;
		if (HudState.countdown <= 0 || !motion)
			return;
		if (countdownStartedAt < 0)
			countdownStartedAt = now;
		var clip = motion.clips[String(HudState.countdown)] || motion.clips['5'];
		var frame = Math.min(motion.lastFrame, Math.max(0,
			Math.floor((now - countdownStartedAt) * motion.fps / (1000 * HudState.countdownStep))));
		countdownPose[0] = sampleCurve(clip.x, frame) / motion.referenceScale[0];
		countdownPose[1] = sampleCurve(clip.y, frame) / motion.referenceScale[1];
	}

	// one header slot: name, HP heart, warning glow and EX capsule. side is
	// the slot's id suffix (Left, Right, L1, L2, R1, R2); a missing player
	// hides the slot
	function renderMark(side, player)
	{
		setClass(el['Slot' + side], 'slotEmpty' + side, 'is-empty', !player);
		if (!player)
			return;
		setText('Name' + side, String(player.name));
		var hp = Math.round(Number(player.health));
		var hpMax = Math.max(1, Math.round(Number(player.healthMax)));
		var panel = el['Mark' + side];
		setClass(panel, 'mark' + side + 'Dead', 'mk-dead', hp <= 0);
		setClass(panel, 'mark' + side + 'Low', 'mk-low', hp === 1);
		setClass(panel, 'mark' + side + 'Full', 'mk-full', hp > 1);
		var pulse = hp === 1 ? hpLowPulseBucket : 0;
		for (var pb = 1; pb <= 4; pb++)
			setClass(panel, 'mark' + side + 'Pulse' + pb, 'mk-pulse-' + pb, pulse === pb);
		// the mini EX capsule, filled to the player's gauge
		var frac = Math.max(0, Math.min(1, Number(player.gaugeValue || 0) / Math.max(1, Number(player.gaugeMax || 1))));
		var capW = (EX_CAP_INNER * frac).toFixed(1) + 'px';
		if (shown['exCapW' + side] !== capW)
		{
			shown['exCapW' + side] = capW;
			el['ExCapFill' + side].style.width = capW;
		}
		setClass(el['ExCap' + side], 'exCapFill' + side, 'has-fill', frac > 0.0001);
		setClass(el['ExCap' + side], 'exCapFull' + side, 'is-full', frac >= 0.9999);
		// the warning glow behind the mark, steady while at 1 HP
		setWarn(el['MarkWarn' + side], 'markWarn' + side, hp === 1 ? warnSteady : 0);
	}

	// inner width of the EX capsule (130.4 px less its 2.37 px border)
	var EX_CAP_INNER = 125.66;

	// from this many stacks a won grab kills (pmove.h ARCHGRAB_KILL_STACKS)
	var GRAB_KILL_STACKS = 3;

	// shows a warning panel at the given opacity, or hides it at 0
	function setWarn(panel, key, level)
	{
		var on = level > 0.01;
		setClass(panel, key + 'On', 'is-on', on);
		if (!on)
			return;
		var op = level.toFixed(2);
		if (shown[key + 'Op'] !== op)
		{
			shown[key + 'Op'] = op;
			panel.style.opacity = op;
		}
	}

	// app.js drawBossHeader's texts
	function renderBoss(s)
	{
		var waiting = s.archPhase === 'WARMUP';
		setClass(el.Hud, 'archWaiting', 'arch-waiting', waiting);
		setText('BossTitle', waiting ? 'WAITING FOR ARCHSTILETTO' : 'ARCHSTILETTO');
		var frac = Math.min(1, Math.max(0, s.bossHealth) / Math.max(1, s.bossHealthMax));
		var fillW = (540 * frac).toFixed(1) + 'px';
		if (shown.bossFillW !== fillW)
		{
			shown.bossFillW = fillW;
			el.BossFill.style.width = fillW;
		}
		setClass(el.BossFill, 'bossEmpty', 'is-empty', frac <= 0);
		setText('BossHp', waiting ? '\u2014' : Math.ceil(s.bossHealth) + ' / ' + Math.ceil(s.bossHealthMax) + ' HP');
		setText('BossAlive', s.challengersAlive + ' CHALLENGERS ALIVE');
		var seconds = Math.max(0, Math.ceil(s.bossTimeRemaining));
		var clock = Math.floor(seconds / 60) + ':' + pad2(seconds % 60);
		setText('BossClock', waiting ? 'WARMUP' : !s.captureOpen ? 'POINT IN ' + clock :
			s.captureContested ? 'POINT CONTESTED' : s.captureSide ?
			(s.captureSide === 1 ? 'BOSS ' : 'CHALLENGERS ') + s.captureProgress + '%' : 'CAPTURE TO WIN');
		var install = '';
		if (!waiting)
		{
			if (s.bossInstall > 0)
				install = (s.bossInstall === 2 ? 'VANISH' : 'RAGE') + ' INSTALL  ' + Math.ceil(s.bossInstallTime) + 's';
			else
			{
				install = 'INSTALL: ' + (s.bossInstallMode === 1 ? 'VANISH' : 'RAGE');
				if (s.bossInstallMode !== 1)
					install += '  (RAGE ' + Math.floor(s.bossRage) + '/' + Math.ceil(s.bossRageMax) + ')';
				if (s.archPhase === 'COUNTDOWN')
					install += '  -  RELOAD TO SWITCH';
			}
		}
		setText('BossInstall', install);
		setClass(el.BossInstall, 'installRage', 'is-rage', s.bossInstall === 1);
		setClass(el.BossInstall, 'installVanish', 'is-vanish', s.bossInstall === 2);
	}

	function pad2(n)
	{
		return (n < 10 ? '0' : '') + n;
	}

	function render()
	{
		var s = HudState;

		// match header lane: the boss header in Archstiletto, WARMUP in a
		// Duel warmup, otherwise the clock/score header (app.js drawMatchHeader)
		setClass(el.Hud, 'arch', 'arch', s.archstiletto);
		setClass(el.Hud, 'duelWarmup', 'duel-warmup', !s.archstiletto && s.duelWarmup);
		if (s.archstiletto)
			renderBoss(s);
		// the objective header: which group, or only the clock, or nothing
		var layout = HEADER_LAYOUTS[s.mode] || (s.hasTimer ? 'timer' : '');
		setClass(el.Hud, 'hdr1v1', 'hdr-1v1', layout === '1v1');
		setClass(el.Hud, 'hdr2v2', 'hdr-2v2', layout === '2v2');
		setClass(el.Hud, 'hdrTimer', 'hdr-timer', layout === 'timer');
		if (layout === '1v1')
		{
			renderMark('Left', s.playerOne);
			renderMark('Right', s.playerTwo);
		}
		else if (layout === '2v2')
		{
			renderMark('L1', s.teams[0][0]);
			renderMark('L2', s.teams[0][1]);
			renderMark('R1', s.teams[1][0]);
			renderMark('R2', s.teams[1][1]);
		}

		// the countdown number and the countdown-only lane (spectators)
		setClass(el.Hud, 'countdownOn', 'countdown-on', s.countdown > 0);
		if (s.countdown > 0)
		{
			setText('Countdown', String(s.countdown));
			var pose = 'scale( ' + countdownPose[0].toFixed(3) + ', ' + countdownPose[1].toFixed(3) + ' )';
			if (shown.countdownPose !== pose)
			{
				shown.countdownPose = pose;
				el.Countdown.style.transform = pose;
			}
		}
		setClass(el.Hud, 'countdownOnly', 'countdown-only', s.countdownOnly);

		// Freeze Tag (app.js drawFreezeTagStatus)
		var frozen = s.freezeTag && s.frozen;
		setClass(el.Hud, 'frozenOn', 'frozen-on', frozen);
		if (frozen)
		{
			setText('FreezeHint', s.freezeSuddenDeath ? 'No thawing in sudden death' : 'Teammate rescue: ' + Math.floor(s.thawPercent) + '%');
			var thawW = s.freezeSuddenDeath ? '0px' : (680 * s.thawPercent / 100).toFixed(1) + 'px';
			if (shown.thawW !== thawW)
			{
				shown.thawW = thawW;
				el.FreezeBar.style.width = thawW;
			}
		}

		// the boss's gauge: the EX plate becomes the chosen Install's name
		setClass(el.Hud, 'resRage', 'res-rage', s.resourceType === 'rage' || s.resourceType === 'drive');
		setClass(el.Hud, 'resDrive', 'res-drive', s.resourceType === 'drive');
		if (s.resourceType === 'rage')
			setText('RageLabel', s.bossInstallMode === 1 ? 'VANISH' : 'RAGE');
		else if (s.resourceType === 'drive')
			setText('RageLabel', 'DRIVE');

		var speedStr = String(Math.min(Math.max(0, Math.floor(s.speed)), 999));
		while (speedStr.length < 3)
			speedStr = '0' + speedStr;
		setText('Speed', speedStr);

		var t = isNaN(s.matchTimeSeconds) ? 0 : s.matchTimeSeconds;
		setText('Timer', pad2(Math.floor(t / 60)) + ':' + pad2(t % 60));

		// health icon: state art, damage shake, red flash, blue at full health
		var hud = el.Hud;
		var state = s.healthVisualState;
		setClass(hud, 'hpNormal', 'hp-normal', state === 'normal');
		setClass(hud, 'hpLow', 'hp-low', state === 'low');
		setClass(hud, 'hpDead', 'hp-dead', state === 'dead');
		var full = state === 'normal' && Math.round(s.health) > 0 && Math.round(s.health) >= s.healthMax;
		var pulse = state === 'low' && hpShakeTimer <= 0 ? hpLowPulseBucket : 0;
		setClass(el.HpBox, 'hpRed', 'hp-red', hpShakeFlashRed);
		setClass(el.HpBox, 'hpBlue', 'hp-blue', full && hpShakeTimer <= 0);
		for (var pb = 1; pb <= 4; pb++)
			setClass(el.HpBox, 'hpPulse' + pb, 'hp-pulse-' + pb, pulse === pb);
		var shake = 'translate3d( ' + hpShakeOx.toFixed(1) + 'px, ' + hpShakeOy.toFixed(1) + 'px, 0px )';
		if (shown.shake !== shake)
		{
			shown.shake = shake;
			el.HpBox.style.transform = shake;
		}

		// the ammo slot by hero: Archstiletto has no gun, Juliet's charge
		// fills the circle like a pie, Vagrant's circle greys out while his
		// knife is on cooldown, every other hero counts the rounds in the clip
		var ammoMode = AMMO_MODES[s.hero] || 'count';
		var hideAmmo = ammoMode === 'none';
		setClass(hud, 'ammoNone', 'ammo-none', ammoMode === 'none');
		setClass(hud, 'ammoCount', 'ammo-count', ammoMode === 'count');
		setClass(hud, 'ammoCharge', 'ammo-charge', ammoMode === 'charge');
		setClass(hud, 'ammoCooldown', 'ammo-cooldown', ammoMode === 'cooldown');
		setClass(hud, 'heroCollier', 'hero-collier', s.hero === 'collier');
		setClass(hud, 'heroJuliet', 'hero-juliet', s.hero === 'juliet');

		var now = Date.now();
		var ammoOut = false;
		var pieFrac = 1;
		var reloadLeft = s.reloadSeconds;
		if (ammoMode === 'count')
			ammoOut = Math.round(s.ammoCurrent) <= 0 || s.reloadSeconds > 0;
		else if (ammoMode === 'charge')
			pieFrac = Math.max(0, Math.min(1, s.ammoCurrent / 100));  // charge %
		else if (ammoMode === 'cooldown')
		{
			ammoOut = s.knifeCooldown > 0;
			reloadLeft = s.knifeCooldown;
		}
		setClass(el.AmmoGlyph, 'ammoEmpty', 'is-empty', ammoOut);
		// the pie: radial() hides the wedge clockwise from its start angle
		var pieClip = pieFrac >= 0.999 ? 'none'
			: 'radial( 50% 50%, ' + (360 * pieFrac).toFixed(1) + 'deg, ' + (360 * (1 - pieFrac)).toFixed(1) + 'deg )';
		if (shown.pieClip !== pieClip)
		{
			shown.pieClip = pieClip;
			el.AmmoPie.style.clip = pieClip;
		}
		watchAttempt('ammo', '+attack', ammoOut, now);
		setWarn(el.AmmoWarn, 'ammoWarn', hideAmmo ? 0 : flashLevel('ammo', now));
		setWarn(el.HpWarn, 'hpWarn', state === 'low' ? warnSteady : 0);

		setText('Clip', String(Math.round(s.ammoCurrent)));
		setText('Reserve', String(Math.max(0, Math.round(s.ammoMax))));
		var pipCount = Math.min(s.abilityCharges, s.abilityChargeMax);
		for (var i = 0; i < 3; i++)
			setClass(el['Pip' + i], 'pip' + i, 'on', i < pipCount);

		var tracksCd = s.hero === 'vagrant' || s.hero === 'archstiletto' || s.hero === 'archstiletto_boss';
		var julietPct = s.hero === 'juliet' ? Math.round(s.abilityStored * 100) : -1;
		var genericReady = (tracksCd && s.abilityCooldown <= 0) || (julietPct > 0);
		var genericSpent = (tracksCd && s.abilityCooldown > 0) || (julietPct === 0);
		setClass(el.AbilityGeneric, 'genReady', 'is-ready', genericReady);
		setClass(el.AbilityGeneric, 'genSpent', 'is-spent', genericSpent);
		var collierOut = s.hero === 'collier' && pipCount <= 0;
		watchAttempt('ability', '+hero_tool', genericSpent || collierOut, now);
		setWarn(el.AbilityWarn, 'abilityWarn', flashLevel('ability', now));
		if (julietPct >= 0)
		{
			setText('JulietStored', String(julietPct));
			setClass(el.JulietStored, 'julEmpty', 'is-empty', julietPct <= 0);
		}

		var showReload = !hideAmmo && ammoMode !== 'charge' && reloadLeft > 0;
		setClass(hud, 'reloading', 'reloading', showReload);
		if (showReload)
			setText('Reload', reloadLeft.toFixed(1));

		var gaugeFrac = Math.max(0, Math.min(1, s.resource / Math.max(1, s.resourceMax)));
		setClass(el.GaugeFillClip, 'gaugeEmpty', 'is-empty', gaugeFrac <= 0.0001);
		var fillW = (482 * gaugeFrac).toFixed(1) + 'px';
		if (shown.gaugeFillW !== fillW)
		{
			shown.gaugeFillW = fillW;
			el.GaugeFillClip.style.width = fillW;
		}
		// Drive: the old gauge's five segments, the thick end emptying first
		// so the last charge is at the tip (sokky); DRIVE_EDGES are its
		// notches in the 674 px texture. The clip starts at the first full
		// segment and the art inside it moves back left by as much.
		if (s.resourceType === 'drive')
		{
			var charges = Math.max(0, Math.min(5, s.resourceCount));
			var driveCut = DRIVE_W * DRIVE_EDGES[5 - charges] / 674;
			var driveKey = driveCut.toFixed(1);
			if (shown.driveCut !== driveKey)
			{
				shown.driveCut = driveKey;
				el.DriveFillClip.style.transform = 'translate3d( ' + driveKey + 'px, 0px, 0px )';
				el.DriveFillClip.style.width = (DRIVE_W - driveCut).toFixed(1) + 'px';
				el.DriveFillArt.style.transform = 'translate3d( -' + driveKey + 'px, 0px, 0px )';
			}
		}
		setText('ExCount', String(s.resourceCount));
		setClass(hud, 'driveMax', 'drive-max', !!s.resourceAtMax);

		setClass(hud, 'grabOn', 'grab-on', s.grabStacks >= 0);
		setClass(hud, 'grabKills', 'grab-kills', s.grabStacks >= GRAB_KILL_STACKS);
		for (var g = 0; g < 5; g++)
			setClass(el['Grab' + g], 'grab' + g, 'on', g < s.grabStacks);

		for (var c = 0; c < 3; c++)
		{
			var cd = s.cooldowns[c];
			setClass(el['Cooldown' + c], 'cdShown' + c, 'shown', !!cd);
			setClass(el['Cooldown' + c], 'cdReady' + c, 'ready', !!cd && cd.ready);
			var label = '';
			if (cd && !cd.ready && cd.value > 0)
				label = cd.value < 10 ? cd.value.toFixed(1) : String(Math.round(cd.value));
			setClass(el['CdTime' + c], 'cdTimeShown' + c, 'shown', label !== '');
			setText('CdTime' + c, label);
		}
	}

	function tick()
	{
		fitView();
		refreshState();
		updateHpShake(Date.now());
		updateWarnPulse(Date.now());
		updateCountdownAnimation(Date.now());
		render();
		$.Schedule(1 / 60, tick);
	}

	function init()
	{
		['Hud', 'CenterCluster', 'HpBox', 'Speed', 'Timer',
			'Clip', 'Reserve', 'Reload', 'AmmoPie', 'ExCount', 'GaugeFillClip', 'DriveFillClip', 'DriveFillArt', 'Pip0', 'Pip1', 'Pip2', 'AbilityGeneric',
			'JulietStored', 'Cooldown0', 'Cooldown1', 'Cooldown2', 'CdTime0', 'CdTime1', 'CdTime2', 'Stage',
			'Left', 'BossTitle', 'BossFill', 'BossHp', 'BossAlive', 'BossClock', 'BossInstall',
			'AbilityWarn', 'HpWarn', 'AmmoWarn', 'AmmoGlyph', 'Countdown', 'FreezeHint', 'FreezeBar', 'RageLabel', 'CountdownStage',
			'Grab0', 'Grab1', 'Grab2', 'Grab3', 'Grab4'].forEach(function (id) { el[id] = $('#' + id); });
		// the objective header's player slots
		['Left', 'Right', 'L1', 'L2', 'R1', 'R2'].forEach(function (side) {
			['Slot', 'Name', 'Mark', 'MarkWarn', 'ExCap', 'ExCapFill'].forEach(function (part) {
				el[part + side] = $('#' + part + side);
			});
		});

		loadArt(el.Hud);

		tick();
	}

	init();
	// Flash('ammo' | 'ability') starts a double pulse by hand (for testing)
	return { State: HudState, Receive: applyHudData, Flash: function (which) { warnFlash[which] = Date.now(); } };
})();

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
		hero: '',
		abilityCharges: 3,
		abilityChargeMax: 3,
		abilityCooldown: 0,
		abilityStored: 0,
		reloadSeconds: 0,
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
		freezeSuddenDeath: false
	};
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
			}
		}

		var clip = cvarNum('webcore_hud_clip', -1);
		var reserve = cvarNum('webcore_hud_ammo_max', -1);
		if (clip >= 0) HudState.ammoCurrent = Math.round(clip);
		if (reserve >= 0) HudState.ammoMax = Math.round(reserve);

		HudState.reloadSeconds = Math.max(0, cvarNum('webcore_hud_reload', HudState.reloadSeconds));

		HudState.cooldowns = [];
		for (var i = 0; i < 3; i++)
		{
			var cd = cvarNum('webcore_hud_cooldown_' + i, -1);
			if (cd >= 0)
				HudState.cooldowns.push({ value: cd, ready: cd <= 0 });
		}
	}

	// --- art: the page's own image pack (assets-data.js), as the canvas drew it ---

	// the file each pack entry was made from, if the pack is missing
	var ASSET_FILES = {
		hudring: 'hudring.png', timeIndicator: 'time_indicator.svg', hpFull: 'hp_vector.svg', hpLow: 'heart_brokenv2.svg',
		hpDead: 'hp_dead_vector.svg', exIndicator: 'ex_indicator.svg', abilityPip: 'abilitypip1.png',
		abilityChargesGeneric: 'abilityChargesGeneric.svg',
		union: 'union.svg', gaugeEmpty: 'gauge-empty.svg', gaugeFull: 'gauge-full.svg',
		circlesExt1: 'circles_ext1.svg', deployedCode: 'deployed_code.svg', deblur: 'deblur.svg'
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

	// the header's per-player HP mark (app.js drawMatchHeader hpMarks)
	function renderMark(side, player)
	{
		var hp = Math.round(Number(player.health));
		var hpMax = Math.max(1, Math.round(Number(player.healthMax)));
		var panel = el['Mark' + side];
		setClass(panel, 'mark' + side + 'Dead', 'mk-dead', hp <= 0);
		setClass(panel, 'mark' + side + 'Low', 'mk-low', hp === 1);
		setClass(panel, 'mark' + side + 'Full', 'mk-full', hp > 1);
		setClass(panel, 'mark' + side + 'Blue', 'mk-blue', hp > 1 && hp >= hpMax);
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

	// inner width of the EX capsule (92.4 px less its 2.37 px border)
	var EX_CAP_INNER = 87.66;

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
		renderMark('Left', s.playerOne);
		renderMark('Right', s.playerTwo);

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
		setClass(el.Hud, 'resRage', 'res-rage', s.resourceType === 'rage');
		if (s.resourceType === 'rage')
			setText('RageLabel', s.bossInstallMode === 1 ? 'VANISH' : 'RAGE');

		var speedStr = String(Math.min(Math.max(0, Math.floor(s.speed)), 999));
		while (speedStr.length < 3)
			speedStr = '0' + speedStr;
		setText('Speed', speedStr);

		var t = isNaN(s.matchTimeSeconds) ? 0 : s.matchTimeSeconds;
		setText('Timer', pad2(Math.floor(t / 60)) + ':' + pad2(t % 60));
		setText('ScoreLeft', String(s.playerOne.score));
		setText('ScoreRight', String(s.playerTwo.score));
		setText('NameLeft', String(s.playerOne.name));
		setText('NameRight', String(s.playerTwo.name));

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

		var hideAmmo = s.hero === 'archstiletto' || s.hero === 'archstiletto_boss' || s.hero === 'juliet';
		setClass(hud, 'hideAmmo', 'hide-ammo', hideAmmo);
		setClass(hud, 'heroCollier', 'hero-collier', s.hero === 'collier');
		setClass(hud, 'heroJuliet', 'hero-juliet', s.hero === 'juliet');

		setClass(hud, 'ammoCount', 'ammo-count', cvarNum('hud_ammoCount', 0) > 0);
		var now = Date.now();
		var ammoOut = !hideAmmo && (Math.round(s.ammoCurrent) <= 0 || s.reloadSeconds > 0);
		setClass(el.AmmoGlyph, 'ammoEmpty', 'is-empty', ammoOut);
		watchAttempt('ammo', '+attack', ammoOut, now);
		setWarn(el.AmmoWarn, 'ammoWarn', hideAmmo ? 0 : flashLevel('ammo', now));
		setWarn(el.HpWarn, 'hpWarn', state === 'low' ? warnSteady : 0);

		setText('Clip', Math.round(s.ammoCurrent) + '|');
		setText('Reserve', String(Math.round(s.ammoMax)));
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

		setClass(hud, 'reloading', 'reloading', s.reloadSeconds > 0);
		if (s.reloadSeconds > 0)
			setText('Reload', s.reloadSeconds.toFixed(1));

		var gaugeFrac = Math.max(0, Math.min(1, s.resource / Math.max(1, s.resourceMax)));
		setClass(el.GaugeFillClip, 'gaugeEmpty', 'is-empty', gaugeFrac <= 0.0001);
		var fillW = (482 * gaugeFrac).toFixed(1) + 'px';
		if (shown.gaugeFillW !== fillW)
		{
			shown.gaugeFillW = fillW;
			el.GaugeFillClip.style.width = fillW;
		}
		setText('ExCount', String(s.resourceCount));
		setClass(hud, 'driveMax', 'drive-max', !!s.resourceAtMax);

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

	// --- EX / Groove Gauge action cut-in ---
	// When the local player commits a Groove Action (EX Pulse, Drive Pulse,
	// Double Lasers, the boss's Rage Install) the client game bumps
	// webcore_hud_groove_action ("<sequence> <kind>", HeroActions_PublishHud).
	// A band with the hero's portrait then slams in from the left edge,
	// holds with a glint, and whips back out: 1.25 s in all. Every layer is
	// sampled from the tables below at 35 ms steps, so it moves on held
	// poses, like hand-drawn animation on twos, rather than smooth tweens.
	// Only the player who used the action sees it, never while dead or
	// spectating, and at most one starts every 1.5 s.
	var CUTIN_LENGTH = 1250;        // ms until the overlay collapses
	var CUTIN_STEP = 35;            // ms per held pose
	var CUTIN_GAP = 1500;           // ms between two cut-ins
	var CUTIN_ECHO_LAG = 35;        // ms the coloured afterimage trails by (one pose)
	var CUTIN_NAMES = { 1: 'DOUBLE LASERS', 2: 'EX PULSE', 3: 'DRIVE PULSE', 4: 'RAGE INSTALL' };
	// the afterimage's colour per hero (placeholder picks), else the default
	var CUTIN_COLORS = { collier: '#f7ab31', juliet: '#ff5fa2', vagrant: '#4fd2ff', clazy: '#b8a2ff',
		beaumont: '#ffc93c', archstiletto: '#e4141f', archstiletto_boss: '#e4141f', angel: '#f3dc8f',
		motionblue: '#3c8cff', skipstream: '#5affb4' };
	var CUTIN_DEFAULT_COLOR = '#e4141f';

	// [ms, value] keys, linear between keys, held before the first and after the last
	var CUTIN_KEYS = {
		// the rig: slam in with an overshoot, hold, a small pose change for
		// the second hold, an anticipation nudge right, then out to the left
		x: [[0, -1100], [35, -560], [70, -150], [105, 36], [140, 12], [175, 0], [930, 0], [965, 14], [1020, 14],
			[1055, -260], [1090, -800], [1150, -1250]],
		y: [[0, 0], [540, 0], [552, -8]],
		rot: [[0, 1.5], [175, -0.45], [540, -0.45], [552, 0.3], [1020, 0.3], [1150, -3]],
		scale: [[0, 1.04], [175, 1.015], [1020, 1.015], [1150, 1.07]],
		// the portrait starts further out and bigger, and settles (a parallax punch)
		artX: [[0, -90], [175, 0]],
		artScale: [[0, 1.16], [175, 1.024]],
		shadow: [[0, 0], [175, 0.5], [930, 0.5], [1035, 0]],
		flash: [[0, 1], [105, 1], [210, 0]],
		// the afterimage shows on the way in and again for the exit
		echo: [[0, 0.8], [280, 0], [930, 0], [931, 0.8], [1090, 0.5], [1150, 0]],
		frameFlash: [[0, 0], [104, 0], [105, 0.96], [280, 0], [930, 0], [932, 0.85], [1060, 0]],
		// two glint sweeps: down the band, then back up fainter
		glintY: [[172, -120], [426, 420], [632, 420], [886, -120]],
		glint: [[171, 0], [172, 1], [426, 1], [427, 0], [631, 0], [632, 0.6], [886, 0.6], [887, 0]]
	};

	// which ink frame shows when: 0 on the way in, 1 for the first hold,
	// 2 for the second, 0 again for the exit
	function cutInFrame(t)
	{
		if (t < 92) return 0;
		if (t < 552) return 1;
		if (t < 932) return 2;
		return 0;
	}

	var cutIn = { seq: null, start: -1, last: -1e9, portraits: {} };

	function cutInKey(name, t)
	{
		var keys = CUTIN_KEYS[name];
		if (t <= keys[0][0])
			return keys[0][1];
		for (var i = 1; i < keys.length; i++)
		{
			var a = keys[i - 1], b = keys[i];
			if (t < b[0])
				return a[1] + (b[1] - a[1]) * (t - a[0]) / (b[0] - a[0]);
		}
		return keys[keys.length - 1][1];
	}

	// the hero's entityDef name, for its portrait
	function cutInHeroId()
	{
		if (HudState.hero)
			return 'hero_' + HudState.hero;
		var raw = fteQuery('getclient');
		try { var hero = raw ? JSON.parse(raw).hero : ''; return hero ? String(hero) : ''; } catch (e) { return ''; }
	}

	// asks the engine for the portrait once per hero; true when it has one
	function cutInPortrait(id)
	{
		if (!id)
			return false;
		if (cutIn.portraits[id] === undefined)
		{
			var have = false;
			try { have = (JSON.parse(fteQuery('flow:portraits:' + id) || '{}').have || []).indexOf(id) >= 0; } catch (e) {}
			cutIn.portraits[id] = have;
		}
		return cutIn.portraits[id];
	}

	function startCutIn(kind, now)
	{
		var id = cutInHeroId();
		var short = id.replace(/^hero_/, '');
		var have = cutInPortrait(id);
		if (have)
			el.CutInPortrait.SetImage('$rt:portrait_' + id);
		el.CutInArt.SetHasClass('no-portrait', !have);
		el.CutInInitial.text = short ? short.charAt(0).toUpperCase() : '';
		el.CutInName.text = cvarNum('hud_cutinName', 1) > 0 ? (CUTIN_NAMES[kind] || 'GROOVE ACTION') : '';
		el.CutInEcho.style.backgroundColor = CUTIN_COLORS[short] || CUTIN_DEFAULT_COLOR;
		cutIn.start = now;
		cutIn.last = now;
		shown.cutInPose = null;
	}

	// polled with the rest of the state: a new sequence number is a new action
	function watchCutIn(now)
	{
		var raw = fteQuery('cvar:webcore_hud_groove_action');
		var parts = raw ? String(raw).split(' ') : [];
		var seq = parseInt(parts[0]);
		if (isNaN(seq))
			return;
		var previous = cutIn.seq;
		cutIn.seq = seq;
		// the first value seen (joining, a map change) is adopted silently;
		// a lower one is a new player entity, not an action
		if (previous === null || seq <= previous)
			return;
		if (cvarNum('hud_cutin', 1) <= 0 || HudState.countdownOnly || Math.round(HudState.health) <= 0)
			return;
		if (now - cutIn.last < CUTIN_GAP)
			return;
		startCutIn(parseInt(parts[1]) || 0, now);
	}

	function renderCutIn(now)
	{
		var playing = cutIn.start >= 0 && now - cutIn.start < CUTIN_LENGTH;
		if (!playing)
			cutIn.start = -1;
		setClass(el.CutIn, 'cutInPlaying', 'is-playing', playing);
		if (!playing)
			return;
		var t = Math.floor((now - cutIn.start) / CUTIN_STEP) * CUTIN_STEP;
		if (shown.cutInPose === t)
			return;
		shown.cutInPose = t;
		var k = shown.viewH > 0 ? shown.viewH / DESIGN_HEIGHT : 1;
		var x = cutInKey('x', t), y = cutInKey('y', t);
		var sc = cutInKey('scale', t) * k;
		el.CutInRig.style.transform = 'translate3d( ' + (x * k).toFixed(1) + 'px, ' + (y * k).toFixed(1) + 'px, 0px ) rotateZ( ' +
			cutInKey('rot', t).toFixed(2) + 'deg ) scale3d( ' + sc.toFixed(4) + ', ' + sc.toFixed(4) + ', 1 )';
		var artS = cutInKey('artScale', t).toFixed(3);
		el.CutInArt.style.transform = 'translate3d( ' + cutInKey('artX', t).toFixed(1) + 'px, 0px, 0px ) scale3d( ' + artS + ', ' + artS + ', 1 )';
		// the afterimage sits where the band was a moment ago
		var echoT = Math.max(0, t - CUTIN_ECHO_LAG);
		el.CutInEcho.style.transform = 'translate3d( ' + (cutInKey('x', echoT) - x).toFixed(1) + 'px, 0px, 0px )';
		el.CutInEcho.style.opacity = cutInKey('echo', t).toFixed(2);
		el.CutInShadow.style.opacity = cutInKey('shadow', t).toFixed(2);
		el.CutInFlash.style.opacity = cutInKey('flash', t).toFixed(2);
		el.CutInFrameFlash.style.opacity = cutInKey('frameFlash', t).toFixed(2);
		el.CutInGlint.style.opacity = cutInKey('glint', t).toFixed(2);
		el.CutInGlint.style.transform = 'translate3d( 0px, ' + cutInKey('glintY', t).toFixed(1) + 'px, 0px )';
		var frame = cutInFrame(t);
		for (var f = 0; f < 3; f++)
			el['CutInFrame' + f].style.opacity = f === frame ? '1' : '0';
	}

	function tick()
	{
		fitView();
		refreshState();
		updateHpShake(Date.now());
		updateWarnPulse(Date.now());
		updateCountdownAnimation(Date.now());
		render();
		watchCutIn(Date.now());
		renderCutIn(Date.now());
		$.Schedule(1 / 60, tick);
	}

	function init()
	{
		['Hud', 'CenterCluster', 'HpBox', 'Speed', 'Timer', 'ScoreLeft', 'ScoreRight', 'NameLeft', 'NameRight',
			'Clip', 'Reserve', 'Reload', 'ExCount', 'GaugeFillClip', 'Pip0', 'Pip1', 'Pip2', 'AbilityGeneric',
			'JulietStored', 'Cooldown0', 'Cooldown1', 'Cooldown2', 'CdTime0', 'CdTime1', 'CdTime2', 'Stage',
			'Left', 'BossTitle', 'BossFill', 'BossHp', 'BossAlive', 'BossClock', 'BossInstall', 'MarkLeft', 'MarkRight',
			'ExCapLeft', 'ExCapRight', 'ExCapFillLeft', 'ExCapFillRight', 'MarkWarnLeft', 'MarkWarnRight',
			'AbilityWarn', 'HpWarn', 'AmmoWarn', 'AmmoGlyph', 'Countdown', 'FreezeHint', 'FreezeBar', 'RageLabel', 'CountdownStage',
			'CutIn', 'CutInRig', 'CutInShadow', 'CutInEcho', 'CutInArt', 'CutInPortrait', 'CutInInitial', 'CutInGlint', 'CutInFlash',
			'CutInFrame0', 'CutInFrame1', 'CutInFrame2', 'CutInFrameFlash', 'CutInName'].forEach(function (id) { el[id] = $('#' + id); });

		loadArt(el.Hud);

		tick();
	}

	init();
	// Flash('ammo' | 'ability') starts a double pulse by hand (for testing)
	// CutIn(kind) plays the Groove Action cut-in by hand (for testing)
	return { State: HudState, Receive: applyHudData, Flash: function (which) { warnFlash[which] = Date.now(); },
		CutIn: function (kind) { cutIn.last = -1e9; startCutIn(kind || 2, Date.now()); } };
})();

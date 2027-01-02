// Stiletto's Groove Action cut-in (layout/web/hud/cutin.xml), its own
// full-screen view so it can press against the screen's left edge.
//
// When the local player commits a Groove Action (Double Lasers, EX Pulse,
// Drive Pulse, the boss's Rage Install) the client game's counter moves on
// and hud.qc WebCoreCutIn_Draw calls StilettoCutIn.Trigger(seq, kind).
// A tall panel with the hero then slams in from the left edge, holds with a
// glint, and whips back out: 1.25 s in all. Every layer is sampled from the
// tables below at 35 ms steps, so it moves on held poses, like hand-drawn
// animation on twos, rather than smooth tweens. Only the player who used
// the action sees it, never while dead, and at most one starts every 1.5 s.
// Off by default: hud_exCutIn 1 turns it on, hud_cutinName 0 hides the action's name.
'use strict';

var StilettoCutIn = (function ()
{
	var DESIGN_HEIGHT = 1080;
	var LENGTH = 1250;        // ms until the view empties again
	var STEP = 35;            // ms per held pose
	var GAP = 1500;           // ms between two cut-ins
	var ECHO_LAG = 35;        // ms the coloured afterimage trails by (one pose)
	var NAMES = { 1: 'DOUBLE LASERS', 2: 'EX PULSE', 3: 'DRIVE PULSE', 4: 'RAGE INSTALL', 5: 'PIERCING MAGNUM',
		6: 'TETHER KNIFE', 7: 'SEISMIC VAULT', 8: 'PSYCHO NOVA', 9: 'GRAVITY WELL' };
	// (the names match HeroGrooveLabel_Text; kinds are HERO_GROOVE_ACTION_* in nuclide HeroActions.h)
	// the afterimage's colour per hero (placeholder picks), else the default
	var COLORS = { collier: '#f7ab31', juliet: '#ff5fa2', vagrant: '#4fd2ff', clazy: '#b8a2ff',
		beaumont: '#ffc93c', archstiletto: '#e4141f', archstiletto_boss: '#e4141f', angel: '#f3dc8f',
		motionblue: '#3c8cff', skipstream: '#5affb4' };
	var DEFAULT_COLOR = '#e4141f';

	// [ms, value] keys, linear between keys, held before the first and after the last
	var KEYS = {
		// the rig: slam in from off the left edge with an overshoot, hold, a
		// small pose change for the second hold, an anticipation nudge
		// right, then out to the left
		x: [[0, -760], [35, -390], [70, -100], [105, 30], [140, 10], [175, 0], [930, 0], [965, 14], [1020, 14],
			[1055, -180], [1090, -560], [1150, -900]],
		y: [[0, 0], [540, 0], [552, -8]],
		rot: [[0, 1.5], [175, -0.45], [540, -0.45], [552, 0.3], [1020, 0.3], [1150, -3]],
		scale: [[0, 1.04], [175, 1.015], [1020, 1.015], [1150, 1.07]],
		// the hero starts further out and bigger, and settles (a parallax punch)
		artX: [[0, -90], [175, 0]],
		artScale: [[0, 1.16], [175, 1.024]],
		shadow: [[0, 0], [175, 0.5], [930, 0.5], [1035, 0]],
		flash: [[0, 1], [105, 1], [210, 0]],
		// the afterimage shows on the way in and again for the exit
		echo: [[0, 0.8], [280, 0], [930, 0], [931, 0.8], [1090, 0.5], [1150, 0]],
		frameFlash: [[0, 0], [104, 0], [105, 0.96], [280, 0], [930, 0], [932, 0.85], [1060, 0]],
		// two glint sweeps: down the panel, then back up fainter
		glintY: [[172, 0], [426, 1480], [632, 1480], [886, 0]],
		glint: [[171, 0], [172, 1], [426, 1], [427, 0], [631, 0], [632, 0.6], [886, 0.6], [887, 0]]
	};

	// which ink frame shows when: 0 on the way in, 1 for the first hold,
	// 2 for the second, 0 again for the exit
	function frameAt(t)
	{
		if (t < 92) return 0;
		if (t < 552) return 1;
		if (t < 932) return 2;
		return 0;
	}

	var el = {};
	var state = { start: -1, last: -1e9, pose: null, pics: {} };

	function fteQuery(cmd)
	{
		if (typeof fte_query !== 'function')
			return null;
		try { return fte_query(cmd); } catch (e) { return null; }
	}

	function cvarNum(name, fallback)
	{
		var raw = fteQuery('cvar:' + name);
		var n = parseFloat(raw);
		return isNaN(n) ? fallback : n;
	}

	function key(name, t)
	{
		var keys = KEYS[name];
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

	// the local hero's entityDef name: the arena's spawned hero, else the pick
	function heroId()
	{
		try
		{
			var arena = JSON.parse(fteQuery('getarena') || '{}');
			if (arena.local && arena.local.spawnedHero)
				return String(arena.local.spawnedHero);
		}
		catch (e) {}
		try { var hero = JSON.parse(fteQuery('getclient') || '{}').hero; return hero ? String(hero) : ''; } catch (e) { return ''; }
	}

	// asks the engine for the hero's tall shot once per hero; true when it has one
	function heroPic(id)
	{
		if (!id)
			return false;
		if (state.pics[id] === undefined)
		{
			var have = false;
			try { have = !!JSON.parse(fteQuery('flow:cutinpic:' + id) || '{}').model; } catch (e) {}
			state.pics[id] = have;
		}
		return state.pics[id];
	}

	function start(kind, now)
	{
		var id = heroId();
		var short = id.replace(/^hero_/, '');
		var have = heroPic(id);
		if (have)
			el.CutInHero.SetImage('$rt:cutin_' + id);
		el.CutInArt.SetHasClass('no-hero', !have);
		el.CutInInitial.text = short ? short.charAt(0).toUpperCase() : '';
		el.CutInName.text = cvarNum('hud_cutinName', 1) > 0 ? (NAMES[kind] || 'GROOVE ACTION') : '';
		el.CutInEcho.style.backgroundColor = COLORS[short] || DEFAULT_COLOR;
		state.start = now;
		state.last = now;
		state.pose = null;
	}

	// the client game (hud.qc WebCoreCutIn_Draw) calls this when the local
	// player's Groove Action counter moves on, and draws the view for 1.4 s
	function trigger(seq, kind)
	{
		var now = Date.now();
		if (cvarNum('hud_exCutIn', 0) <= 0 || cvarNum('webcore_hud_health', 1) <= 0)
			return;
		if (now - state.last < GAP)
			return;
		start(kind, now);
	}

	function render(now)
	{
		var playing = state.start >= 0 && now - state.start < LENGTH;
		if (!playing)
			state.start = -1;
		el.CutIn.SetHasClass('is-playing', playing);
		if (!playing)
			return;
		var t = Math.floor((now - state.start) / STEP) * STEP;
		if (state.pose === t)
			return;
		state.pose = t;
		var h = typeof Bulwark !== 'undefined' && Bulwark.Height ? Bulwark.Height() : DESIGN_HEIGHT;
		var k = h > 0 ? h / DESIGN_HEIGHT : 1;
		var x = key('x', t), y = key('y', t);
		var sc = key('scale', t) * k;
		el.CutInRig.style.transform = 'translate3d( ' + (x * k).toFixed(1) + 'px, ' + (y * k).toFixed(1) + 'px, 0px ) rotateZ( ' +
			key('rot', t).toFixed(2) + 'deg ) scale3d( ' + sc.toFixed(4) + ', ' + sc.toFixed(4) + ', 1 )';
		var artS = key('artScale', t).toFixed(3);
		el.CutInArt.style.transform = 'translate3d( ' + key('artX', t).toFixed(1) + 'px, 0px, 0px ) scale3d( ' + artS + ', ' + artS + ', 1 )';
		// the afterimage sits where the panel was a moment ago
		var echoT = Math.max(0, t - ECHO_LAG);
		el.CutInEcho.style.transform = 'translate3d( ' + (key('x', echoT) - x).toFixed(1) + 'px, 0px, 0px )';
		el.CutInEcho.style.opacity = key('echo', t).toFixed(2);
		el.CutInShadow.style.opacity = key('shadow', t).toFixed(2);
		el.CutInFlash.style.opacity = key('flash', t).toFixed(2);
		el.CutInFrameFlash.style.opacity = key('frameFlash', t).toFixed(2);
		el.CutInGlint.style.opacity = key('glint', t).toFixed(2);
		el.CutInGlint.style.transform = 'translate3d( 0px, ' + key('glintY', t).toFixed(1) + 'px, 0px )';
		var frame = frameAt(t);
		for (var f = 0; f < 3; f++)
			el['CutInFrame' + f].style.opacity = f === frame ? '1' : '0';
	}

	function tick()
	{
		render(Date.now());
		$.Schedule(1 / 60, tick);
	}

	['CutIn', 'CutInRig', 'CutInShadow', 'CutInEcho', 'CutInArt', 'CutInHero', 'CutInInitial', 'CutInGlint', 'CutInFlash',
		'CutInFrame0', 'CutInFrame1', 'CutInFrame2', 'CutInFrameFlash', 'CutInName'].forEach(function (id) { el[id] = $('#' + id); });
	tick();

	// Play(kind) plays it by hand (for testing; the view is only drawn while
	// the client game plays one, so use it with ui_open)
	return { Trigger: trigger, Play: function (kind) { state.last = -1e9; start(kind || 1, Date.now()); } };
})();

window.StilettoCutIn = StilettoCutIn;

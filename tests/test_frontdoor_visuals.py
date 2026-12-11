"""Exercise the production frontdoor renderer with bounded, synthetic state.

These are not native controller/kit or hardware performance tests.
"""
import importlib.util
import json
import re
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
MENU_SCENES = (79, 81, 82, 83, 84)


def box(draw):
    v = draw['vertices']
    return ((min(v[::4]) + 1) / 2, (1 - max(v[1::4])) / 2,
            (max(v[::4]) + 1) / 2, (1 - min(v[1::4])) / 2)


class FrontdoorVisualTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which('cc') or shutil.which('gcc')) or not importlib.util.find_spec('PIL'):
            raise unittest.SkipTest('Host C compiler/Pillow unavailable')
        cls.temp = tempfile.TemporaryDirectory(prefix='pesnx-frontdoor-layout-')
        cls.addClassCleanup(cls.temp.cleanup)
        result = subprocess.run(
            [sys.executable, str(ROOT / 'tools/preview_frontdoor.py'), cls.temp.name, '--geometry-only'],
            cwd=ROOT, capture_output=True, text=True, timeout=90)
        if result.returncode:
            raise AssertionError(result.stdout + result.stderr)
        cls.frames = {p.stem: json.loads(p.read_text()) for p in Path(cls.temp.name).glob('*.json')
                      if p.stem != 'provenance'}
        cls.motion = {p.stem: json.loads(p.read_text()) for p in (Path(cls.temp.name) / 'motion').glob('*.json')
                      if not p.stem.startswith('idle-')}
        cls.idle = {p.stem: json.loads(p.read_text()) for p in (Path(cls.temp.name) / 'motion').glob('idle-*.json')}
        cls.source = (ROOT / 'source/frontdoor_overlay.inc').read_text()

    def test_full_flow_fits_native_budgets_and_screen(self):
        # The C driver also checks a vertex-buffer canary and immutable input.
        self.assertEqual(len(self.frames), 98)
        for name, draws in self.frames.items():
            with self.subTest(frame=name):
                self.assertLess(len(draws), 384)
                self.assertLess(sum(len(d['vertices']) // 24 for d in draws), 4096)
                for d in draws:
                    for value in box(d):
                        self.assertGreaterEqual(value, -.001)
                        self.assertLessEqual(value, 1.001)

    def test_exhibition_models_flank_the_full_lineup_and_action_rail(self):
        loading = self.frames['16a-exhibition-hub-loading']
        frame = self.frames['16b-exhibition-hub-models']
        players = [box(draw) for draw in frame if draw['texture'] in (87, 88)]
        self.assertEqual(len(players), 2)
        self.assertLess(players[0][2], .293)
        self.assertGreater(players[1][0], .707)
        self.assertAlmostEqual(players[0][0], 1 - players[1][2], places=4)
        self.assertLess(max(player[1] for player in players), .08)
        self.assertLess(max(player[3] for player in players), .784)
        self.assertFalse(any(draw['texture'] in (87, 88) for draw in loading))
        title_text = [draw for draw in frame if draw['kind'] == 1 and box(draw)[1] < .11]
        self.assertEqual(len(title_text), 1)
        self.assertGreater(box(title_text[0])[0], .40)
        lineup = [box(draw) for draw in frame if draw['kind'] == 1 and
                  .328 < box(draw)[1] < .74 and .293 < box(draw)[0] < .707]
        self.assertEqual(len(lineup), 22)

    def test_story_experience_bar_fills_within_each_level(self):
        for frame, expected in (
            ('07g-story-zero-exp', 0.0), ('07b-story-hub', 0.0),
            ('07d-story-result', 5.0 / 25.0), ('07f-story-promotion', 15.0 / 25.0),
        ):
            with self.subTest(frame=frame):
                tracks = [box(d) for d in self.frames[frame] if d['kind'] == 0
                          and abs(box(d)[0] - .065) < .001
                          and abs(box(d)[1] - .781) < .001
                          and abs(box(d)[3] - box(d)[1] - .014) < .001]
                self.assertEqual(len(tracks), 2 if expected else 1)
                self.assertAlmostEqual(tracks[0][2] - tracks[0][0], .247, places=4)
                if expected:
                    self.assertAlmostEqual(tracks[1][2] - tracks[1][0], .247 * expected, places=4)

    def test_story_quest_bars_show_three_separate_objectives(self):
        bars = [box(draw) for draw in self.frames['07c-story-quests'] if draw['kind'] == 0]
        bars = [rect for rect in bars if abs(rect[0] - .534) < .001 and
                abs(rect[3] - rect[1] - .012) < .001]
        self.assertEqual(len(bars), 5)
        for bar, width in zip(bars, [.387, .387, .387, .387/2, .387]):
            self.assertAlmostEqual(bar[2] - bar[0], width, places=4)

    def test_flat_art_is_shared_but_not_master_league_fabric(self):
        for name, draws in self.frames.items():
            with self.subTest(frame=name):
                scenes = [d for d in draws if d['texture'] in MENU_SCENES and d['kind'] == 2]
                if scenes:
                    self.assertEqual(len(scenes), 2 if name == '24-portrait-crossfade' else 1)
                    for scene in scenes:
                        self.assertAlmostEqual(box(scene)[0], .15 if scene['texture'] == 79 else 0)
                        self.assertEqual(box(scene)[1:], (0, 1, 1))
                    self.assertFalse(any(d['texture'] == 70 for d in draws))
                    continue
                background = [d for d in draws if d['texture'] == 70 and d['kind'] == 2]
                self.assertEqual(len(background), 1)
                self.assertEqual(box(background[0]), (0, 0, 1, 1))
                self.assertFalse(any(d['texture'] == 50 for d in draws))
                for d in draws:
                    if d['texture'] != 76:
                        continue
                    v = d['vertices']
                    u0, v0, u1, v1 = v[2], v[3], v[18], v[19]
                    self.assertEqual(int(v0 * 4), int(v1 * 4))
                    self.assertGreaterEqual(v0 % .25, .0018)
                    self.assertLessEqual(v1 % .25, .2482)
                    b = box(d)
                    self.assertAlmostEqual((b[2] - b[0]) * 1280 / ((b[3] - b[1]) * 720),
                                           (u1 - u0) * 1.5 / (v1 - v0), places=3)

    def test_both_featured_teams_keep_their_side_colour(self):
        for name in ['10-select-team-home', '11-select-team-away', '13-two-player-select']:
            draws = self.frames[name]
            # The opaque side art replaces the generic focused-card fill.
            featured = list({tuple(round(v, 5) for v in box(d)): d for d in draws
                             if d['texture'] == 76
                             and abs(box(d)[3] - box(d)[1] - .260) < .001}.values())
            with self.subTest(frame=name):
                self.assertEqual(len(featured), 2)
                self.assertEqual([int(d['vertices'][3] * 4) for d in featured], [0, 1])
                # Rating bars must remain visible on both coloured cards.
                bars = [d for d in draws if d['kind'] == 0 and d['color'] == [1, 1, 1, 1]
                        and abs(box(d)[3] - box(d)[1] - .009) < .001]
                self.assertEqual(len(bars), 6)
        selector = self.source.split('static void fd_selector(', 1)[1].split('static void fd_hub(', 1)[0]
        self.assertNotIn('BROWSE / CONFIRM', selector)
        self.assertNotIn('WAITING FOR', selector)

    def test_hub_buttons_center_the_complete_icon_text_group(self):
        names = [name for name in self.frames if name.startswith('17-hub-')]
        self.assertEqual(len(names), 9)
        for name in names:
            draws = self.frames[name]
            count = int(name.split('-')[2])
            icons = [d for d in draws if d['kind'] in (2, 4) and d['texture'] == 52 and .78 < box(d)[1] < .89]
            labels = [d for d in draws if d['kind'] == 1 and d['texture'] == 2 and .78 < box(d)[1] < .89]
            with self.subTest(frame=name):
                self.assertEqual(len(icons), count)
                self.assertEqual(len(labels), count)
                self.assertEqual(sum(icon['color'][:3] == [1, 1, 1] for icon in icons), 1)
                cells = [(round(icon['vertices'][2]*5), round(icon['vertices'][3]*5)) for icon in icons]
                self.assertEqual(cells, [(1, 3), (2, 3), (0, 3), (4, 0), (3, 2)][:count])
                width = (.93 - (count - 1) * .012) / count
                for i, (icon, label) in enumerate(zip(icons, labels)):
                    ib, lb = box(icon), box(label)
                    center = .035 + i * (width + .012) + width / 2
                    self.assertAlmostEqual((ib[0] + lb[2]) / 2, center, delta=.004)
                    self.assertLess(ib[2], lb[0])
                    self.assertAlmostEqual((ib[1] + ib[3]) / 2, .834, delta=.001)
                    self.assertLess(lb[1], .834)
                    self.assertGreater(lb[3], .834)
        self.assertIn('fd_cap_top(cy,text_h)', self.source)

    def test_large_controller_helpers_stay_in_footer(self):
        for name, draws in self.frames.items():
            if name in ('01-title', '32-loading', '33-prematch-loading'):
                continue
            with self.subTest(frame=name):
                helpers = [d for d in draws if d['kind'] == 2 and 20 <= d['texture'] <= 37
                           and not (name.startswith(('06b-', '06c-', '06d-', '06e-', '06f-',
                                                     '07a-', '07i-')) and box(d)[1] < .9)]
                single = name in ('31-credits', '31a-playlist-info', '37-half-time-overview', '39-full-time-overview',
                                  '44-results-missing-stats', '45-results-1080p', '28b-story-pause-settings-locked')
                self.assertGreaterEqual(len(helpers), 1 if single else 2)
                self.assertLessEqual(len(helpers), 5)
                if 'main-menu' in name or name == '24-portrait-crossfade':
                    self.assertEqual(len(helpers), 2)
                    self.assertTrue(all(box(d)[0] < .23 and box(d)[1] >= .9269 for d in helpers))
                    continue
                for d in helpers:
                    b = box(d)
                    self.assertGreaterEqual(b[1], .9279)
                    self.assertAlmostEqual((b[3] - b[1]) * 720, 38, delta=.1)
                labels = [box(d) for d in draws if d['kind'] == 1 and box(d)[1] > .9279]
                self.assertEqual(len(labels), len(helpers))
                for left, right in zip(labels, labels[1:]):
                    self.assertLess(left[2], right[0] - .025)

    def test_mini_player_popup_has_one_continue_and_two_bounded_arrow_states(self):
        for name in ['06b-mini-players-one', '06c-mini-players-two', '06d-mini-players-1080p',
                     '06e-mini-players-unavailable', '06f-mini-players-handoff']:
            draws = self.frames[name]
            with self.subTest(frame=name):
                confirm = [d for d in draws if d['kind'] == 2 and d['texture'] == 20]
                self.assertEqual(len(confirm), 1)
                b = box(confirm[0])
                self.assertGreater(b[0], .32)
                self.assertLess(b[2], .68)
                self.assertGreater(b[1], .646)
                self.assertLess(b[3], .723)
                arrows = [d for d in draws if d['kind'] == 4 and d['texture'] == 51]
                self.assertEqual(len(arrows), 2)
                alpha = [d['color'][3] for d in arrows]
                self.assertEqual(alpha, [.24, 1] if 'one' in name else
                                 [.24, .24] if 'handoff' in name else [1, .24])
                self.assertAlmostEqual(box(arrows[0])[1], box(arrows[1])[1], places=5)
                # The overlay actually covers the page before the popup/CTA;
                # the background Match selection never receives a second A.
                scrim = next(i for i,d in enumerate(draws)
                             if d['kind'] == 0 and d['color'][3] == .64)
                self.assertLess(scrim, draws.index(confirm[0]))
                self.assertEqual(sum(d['kind'] == 2 and d['texture'] == 21 for d in draws), 1)

    def test_results_share_pause_stats_and_center_all_action_counts(self):
        pause = self.frames['34-pause']
        # The two team strips and stats panel keep exactly the Pause geometry.
        def panels(draws):
            return [tuple(round(v, 5) for v in box(d)) for d in draws
                    if d['texture'] == 76 and abs(box(d)[1] - .104) < .001]
        for name, draws in self.frames.items():
            if int(name[:2]) < 37:
                continue
            with self.subTest(frame=name):
                self.assertEqual(panels(draws), panels(pause))
                labels = [box(d) for d in draws if d['kind'] == 1 and .78 < box(d)[1] < .89]
                count = 3 if name.startswith(('38-', '42-')) else 2 if name.startswith('43-') else 1
                self.assertEqual(len(labels), count)
                start = (1 - count * .296 - (count - 1) * .021) / 2
                for i, label in enumerate(labels):
                    self.assertGreaterEqual(label[0], start + i * .317)
                    self.assertLessEqual(label[2], start + i * .317 + .296)
                for left, right in zip(labels, labels[1:]):
                    self.assertLess(left[2], right[0])
                helper_count = 1 if name.startswith(('37-', '39-', '44-', '45-')) else 4 if count > 1 else 2
                self.assertEqual(sum(d['kind'] == 2 and 20 <= d['texture'] <= 37 for d in draws), helper_count)
        overlay = (ROOT / 'source/overlay.c').read_text()
        route = overlay.split('FrontdoorPage frontdoor_page=FD_NONE;', 1)[1].split('const int native_lab', 1)[0]
        self.assertIn('else if(result_skin || pes_controller_result_top_menu_confirm_active())frontdoor_page=FD_RESULT;', route)
        self.assertLess(route.index('result_transition'), route.index('else if(result_skin ||'))
        self.assertLess(route.index('pause_skin)frontdoor_page'), route.index('else if(result_skin ||'))

    def test_kit_container_helpers_describe_directions_not_player_ownership(self):
        self.assertIn('v->kit_editing ? "PREV KIT" : "LEFT"', self.source)
        self.assertIn('v->kit_editing ? "NEXT KIT" : "RIGHT"', self.source)
        self.assertNotIn('v->kit_editing ? "PREV KIT" : "P1"', self.source)
        self.assertNotIn('v->kit_editing ? "NEXT KIT" : "P2"', self.source)

    def test_adjustable_values_have_paired_arrows_without_numeric_pagination(self):
        for name, count in [('20-stadium', 6), ('21-stadium-last-row', 6),
                            ('22-general-settings', 6), ('23-general-settings-scroll', 6),
                            ('28a-pause-audio-settings', 6),
                            ('30-video-settings', 6), ('30a-video-540p', 6),
                            ('30b-video-1080p', 6), ('29-pause-camera-settings', 4)]:
            arrows = [d for d in self.frames[name] if d['texture'] == 51 and d['kind'] == 4]
            with self.subTest(frame=name):
                self.assertEqual(len(arrows), count * 2)
                for left, right in zip(arrows[::2], arrows[1::2]):
                    lb, rb = box(left), box(right)
                    self.assertAlmostEqual(lb[1], rb[1], places=5)
                    self.assertAlmostEqual(lb[3], rb[3], places=5)
                    self.assertLess(lb[2], rb[0])
        self.assertNotIn('OF %u', self.source)
        self.assertNotIn('%u-%u', self.source)
        self.assertNotIn(' / %u', self.source)

    def test_story_pause_locks_gameplay_and_exposes_audio_controls(self):
        draws = self.frames['28b-story-pause-settings-locked']
        arrows = [d for d in draws if d['texture'] == 51 and d['kind'] == 4]
        self.assertEqual(len(arrows), 2)

    def test_simple_headers_use_one_line_at_each_resolution(self):
        for name in ('20-stadium', '22-general-settings', '29-pause-camera-settings',
                     '30-video-settings', '30a-video-540p', '30b-video-1080p', '31-credits'):
            with self.subTest(frame=name):
                titles = [box(d) for d in self.frames[name]
                          if d['kind'] == 1 and box(d)[1] < .16]
                self.assertEqual(len(titles), 1)
                self.assertGreater(titles[0][1], .028)
                self.assertLess(titles[0][3], .128)

    def test_title_preserves_logo_alpha_and_has_one_start_prompt(self):
        draws = self.frames['01-title']
        logo = [d for d in draws if d['kind'] == 5 and d['texture'] == 56]
        self.assertEqual(len(logo), 1)
        self.assertEqual(logo[0]['color'], [.102, .125, .161, 1])
        self.assertEqual(sum(d['kind'] == 2 and 20 <= d['texture'] <= 37 for d in draws), 1)
        self.assertFalse(any(d['texture'] == 76 and box(d)[1] < .6 for d in draws))

    def test_main_menu_is_five_compact_icon_title_rows_on_the_left(self):
        names = ['02-main-menu', '03-main-menu-modes', '04-main-menu-mini-soccer',
                 '04-main-menu-settings', '05-main-menu-credits']
        logos = []
        for name, portrait, scene in zip(names, (72, 73, 78, 74, 75), (81, 83, 79, 84, 82)):
            draws = self.frames[name]
            icons = [d for d in draws if d['texture'] == 80 and d['kind'] == 4]
            labels = [d for d in draws if d['kind'] == 1 and d['texture'] == 2
                      and box(d)[0] < .23 and box(d)[1] < .9]
            with self.subTest(frame=name):
                self.assertEqual(len(icons), 5)
                self.assertEqual(len(labels), 5)
                self.assertEqual([round(d['vertices'][2] * 11) for d in icons], [0, 2, 4, 3, 1])
                self.assertEqual([d['color'] == [1, 1, 1, 1] for d in icons],
                                 [row == names.index(name) for row in range(5)])
                y = .273
                for i, (icon, label) in enumerate(zip(icons, labels)):
                    ib, lb = box(icon), box(label)
                    self.assertLess(lb[2], .231)
                    self.assertAlmostEqual(lb[0], .093, delta=.001)
                    self.assertLess(ib[2], lb[0])
                    self.assertAlmostEqual((ib[1] + ib[3]) / 2, y + .075 / 2, delta=.001)
                    y += .091
                self.assertEqual([d['texture'] for d in draws if d['kind'] == 2
                                  and d['texture'] in (72, 73, 74, 75, 78)], [portrait])
                self.assertEqual((draws[0]['texture'], draws[0]['color'][3]), (scene, 1))
                logos.append(next(d for d in draws if d['texture'] == 56 and d['kind'] == 5))
        self.assertTrue(all(logo == logos[0] for logo in logos))

    def test_submenus_share_blue_accent_and_distinct_icon_cells(self):
        for name, expected in {
            '06-exhibition': [0, 5], '06a-mini-soccer': [0, 2, 8],
            '08-modes': [2, 6, 7], '08a-league-landing': [9, 10],
            '08b-cup-landing': [9, 10], '07j-story-landing': [9, 10],
        }.items():
            with self.subTest(frame=name):
                draws = self.frames[name]
                self.assertTrue(any(d['kind'] == 0 and d['color'] == [.03, .32, .9, 1] for d in draws))
                cells = [round(d['vertices'][2] * 11) for d in draws
                         if d['texture'] == 80 and d['kind'] == 4]
                self.assertEqual(cells, expected)

    def test_story_model_shares_the_name_and_appearance_editor(self):
        for frame in ('07h-story-name-with-model', '07i-story-hair-with-model'):
            draws = self.frames[frame]
            models = [box(d) for d in draws if d['kind'] == 2 and d['texture'] == 86]
            self.assertEqual(len(models), 1)
            self.assertGreater(models[0][0], .049)
            self.assertLess(models[0][2], .328)
            buttons = [d for d in draws if d['kind'] == 2 and 20 <= d['texture'] <= 37]
            self.assertEqual(sum(box(d)[1] >= .9 for d in buttons), 3)
            arrows = sorted(box(d) for d in buttons if box(d)[1] < .9)
            if frame == '07i-story-hair-with-model':
                self.assertEqual(len(arrows), 2)
                self.assertAlmostEqual(arrows[0][1], arrows[1][1])
                self.assertLess(arrows[0][2], arrows[1][0])
            else:
                self.assertEqual(arrows, [])

    def test_menu_motion_swaps_cutouts_and_white_shape_without_jumps(self):
        self.assertEqual(len(self.motion), 43)
        def panel(draws):
            return [d for d in draws if d['kind'] == 0 and d['color'] == [.982, .987, .993, 1]]
        def edge(draws):
            strips = panel(draws)
            return [(strips[0]['vertices'][4] + 1) / 2,
                    *((strip['vertices'][8] + 1) / 2 for strip in strips)]
        def portraits(draws):
            return [d for d in draws if d['kind'] == 2 and d['texture'] in (72, 73, 74, 75, 78)]
        def scenes(draws):
            return [d for d in draws if d['kind'] == 2 and d['texture'] in MENU_SCENES]
        before, after = self.motion['retarget-before'], self.motion['retarget-after']
        self.assertEqual(panel(before), panel(after))
        self.assertEqual(portraits(before), portraits(after))
        self.assertEqual(scenes(before), scenes(after))
        start, mid, end = (self.motion[f'motion-{n}'] for n in ('00', '04', '08'))
        self.assertEqual(portraits(start)[0]['texture'], 72)
        self.assertEqual(portraits(end)[0]['texture'], 73)
        self.assertEqual(len(portraits(mid)), 2)
        self.assertAlmostEqual(sum(d['color'][3] for d in portraits(mid)), 1, places=5)
        self.assertNotEqual(box(portraits(start)[0]), box(portraits(mid)[0]))
        self.assertEqual(len(panel(mid)), 2)
        target_weight = next(d['color'][3] for d in portraits(mid) if d['texture'] == 73)
        self.assertEqual([d['texture'] for d in scenes(mid)], [81, 83])
        self.assertEqual(scenes(mid)[0]['color'][3], 1)
        self.assertAlmostEqual(scenes(mid)[1]['color'][3], target_weight, places=5)
        for earlier, middle, later in zip(edge(start), edge(mid), edge(end)):
            self.assertAlmostEqual(middle, earlier + (later - earlier) * target_weight, places=5)
        match, modes, mini = map(edge, (start, end, self.motion['motion-16']))
        self.assertLess(mini[0], match[0])
        self.assertGreater(modes[0], match[0])
        for shape in (modes, mini):
            for coordinate, reference in zip(shape, match):
                self.assertAlmostEqual(coordinate - reference, shape[0] - match[0], places=5)

    def test_snapshot_is_read_only_and_legacy_renderer_is_not_drawn_underneath(self):
        snapshot = self.source.split('static void frontdoor_snapshot(', 1)[1].split('static void fd_rect(', 1)[0]
        # These two confirm-state accessors are read-only; "confirm" is the
        # modal's name, not a command to execute it.
        snapshot = re.sub(r'pes_controller_(?:pause|result)_top_menu_confirm_(?:active|focus)\(\)', 'read_only_confirm_state', snapshot)
        self.assertNotRegex(snapshot, r'\b(?:pes_controller|competition_frontend)_\w*(?:set_|move_|input|confirm_|activate|kickoff)\w*\s*\(')
        overlay = (ROOT / 'source/overlay.c').read_text()
        self.assertIn('frontdoor_snapshot(&view,frontdoor_page', overlay)
        self.assertIn('prepare_main_menu_assets(frontdoor_page!=FD_NONE ||', overlay)
        self.assertIn('goto overlay_geometry_ready;', overlay)
        self.assertIn('master_league_draw(&frontdoor_ui);\n    goto overlay_restore;', overlay)

    def test_idle_drift_moves_only_the_cutout_and_loops(self):
        self.assertEqual(len(self.idle), 61)
        reference = self.idle['idle-00']
        different_positions = set()
        for name, draws in self.idle.items():
            with self.subTest(frame=name):
                self.assertEqual(len(draws), len(reference))
                for original, current in zip(reference, draws):
                    if current['texture'] == 72 and current['kind'] == 2:
                        different_positions.add(box(current)[0])
                    else:
                        self.assertEqual(original, current)
        self.assertGreater(len(different_positions), 20)
        self.assertEqual(reference, self.idle['idle-cycle-end'])

    def test_public_png_assets_match_their_manifest_and_decoder_budget(self):
        spec = json.loads((ROOT / 'art/frontdoor/prompts-v2.json').read_text())
        self.assertEqual(spec['mode'], 'built-in image_gen')
        v3 = json.loads((ROOT / 'art/frontdoor/prompts-v3.json').read_text())
        self.assertEqual(v3['mode'], 'built-in image_gen')
        spec['assets'].extend(v3['assets'])
        v146 = json.loads((ROOT / 'art/frontdoor/prompts-v146.json').read_text())
        self.assertEqual(v146['mode'], 'built-in image_gen')
        spec['assets'].extend(v146['assets'])
        for asset in spec['assets']:
            with self.subTest(asset=asset['art']):
                art = (ROOT / asset['art']).read_bytes()
                runtime = (ROOT / asset['runtime']).read_bytes()
                source_size = asset['width'], asset['height']
                runtime_size = asset.get('runtime_width', source_size[0]), asset.get('runtime_height', source_size[1])
                if runtime_size == source_size:
                    self.assertEqual(art, runtime)
                for payload, size in ((art, source_size), (runtime, runtime_size)):
                    self.assertEqual(payload[:8], b'\x89PNG\r\n\x1a\n')
                    w, h = struct.unpack_from('>II', payload, 16)
                    self.assertEqual((w, h), size)
                    self.assertLessEqual(w * h, 2048 * 2048)
                    self.assertLessEqual(max(w, h), 4096)


if __name__ == '__main__':
    unittest.main()

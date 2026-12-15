import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import numpy as np

from optical_quality import (FILMS, IOR, film_statistics, pane_first_surface, pane_statistics, secondary_identity,
                             slab_motion, stationary_glass, stochastic_coverage_ok, strafe_error, temporal_stats,
                             tilted_statistics, water_sky_statistics)


class SecondaryIdentityTest(unittest.TestCase):
    def counters(self, frame, source=7, reflected=3, tag_errors=0, pixel_errors=0):
        keys = ('returns', 'glass-reflections', 'glass-mismatches', 'pixel-mismatches')
        return [dict(frame=str(frame), stage='transport.secondary.first-' + name, count=str(count))
                for name, count in zip(keys, (source, reflected, tag_errors, pixel_errors))]

    def test_balanced_returns_require_both_kinds_of_work_and_an_exact_match(self):
        result = secondary_identity(self.counters(12) + self.counters(13))
        self.assertTrue(result['passed'])
        self.assertEqual((result['frames'], result['glass-reflections'], result['returns']), (2, 6, 14))
        for case in (self.counters(12, tag_errors=1), self.counters(12, pixel_errors=1),
                     self.counters(12, reflected=0), self.counters(12, reflected=7)):
            self.assertFalse(secondary_identity(case)['passed'])

    def test_missing_inconsistent_or_duplicate_audit_cannot_pass(self):
        sample = self.counters(9)
        for bad in ([], sample[:3], sample + sample, self.counters(9, reflected=8),
                    self.counters(9, tag_errors=-1)):
            with self.assertRaises(ValueError):
                secondary_identity(bad)


class OpticalReceiptTest(unittest.TestCase):
    def test_optical_receipt_retains_the_requested_ser_mode(self):
        import world_materials

        for requested, reported, accepted in ((None, 'auto enabled=2', True), ('auto', 'auto enabled=2', True),
                                              ('0', '0 enabled=0', True), ('1', '1 enabled=1', True),
                                              ('1', '1 enabled=0', False), ('auto', '0 enabled=0', False)):
            with self.subTest(requested=requested, reported=reported), tempfile.TemporaryDirectory() as tmp:
                case = Path(tmp)
                client = case / 'client'
                (client / 'radiance').mkdir(parents=True)
                (client / 'radiance/pipeline.yaml').write_text('', encoding='utf8')
                (case / 'console.log').write_text('SER requested=' + reported, encoding='utf8')
                (case / 'algorithm.json').write_text('{"builtIn":"default"}', encoding='utf8')
                (case / 'world-materials.json').write_text('{"mode":"optical-balance","passed":true}', encoding='utf8')
                with (patch.object(world_materials, 'CLIENT', client),
                      patch.object(world_materials, 'recycle'),
                      patch.object(world_materials, 'recorded_shader_pack',
                                   return_value='shaders/world/ray_tracing/default.zip'),
                      patch('optical_quality.verify', return_value={'passed': True}) as verify):
                    def finish():
                        world_materials.retain_completed_run(case, 0, optical_water=False, optical_audit=requested)
                    if accepted:
                        finish()
                    else:
                        with self.assertRaisesRegex(RuntimeError, 'Check failed'):
                            finish()
                    verify.assert_called_once_with(case, audit=requested is not None)
                result = json.loads((case / 'optical-balance.json').read_text(encoding='utf8'))
                self.assertEqual(result['passed'], accepted)
                self.assertEqual(result.get('diagnosticOnly', False), requested is not None)
                if requested is not None:
                    self.assertEqual(result['serModes'], [reported.split(' enabled=')])


class WaterSkyTest(unittest.TestCase):
    def test_gradient_and_speckles(self):
        image = np.full((1440, 2560, 3), 51, dtype=np.uint8)
        image[1000:1188] += (np.arange(188) // 8).astype(np.uint8)[:, None, None]
        image[1100, 700] = 255
        self.assertTrue(water_sky_statistics(image)['passed'])
        image[1000:1188, 580:1980:2] += 9
        self.assertFalse(water_sky_statistics(image)['passed'])

    def test_black_and_wrong_viewport_are_not_clean_sky(self):
        image = np.zeros((1440, 2560, 3), dtype=np.uint8)
        self.assertFalse(water_sky_statistics(image)['passed'])
        with self.assertRaises(ValueError):
            water_sky_statistics(image[:1080, :1920])


class StationaryGlassTest(unittest.TestCase):
    def test_static_texture_and_left_right_motion(self):
        rng = np.random.default_rng(7531)
        texture = rng.integers(60, 180, (16, 64), dtype=np.uint8)
        frames = np.broadcast_to(texture, (48, 16, 64))
        self.assertEqual(temporal_stats(frames)['sigma'], 0)
        for sign in (1, -1):
            pattern = rng.integers(0, 32, texture.shape, dtype=np.uint8)
            moving = np.stack([texture + np.roll(pattern, sign * i, axis=1) for i in range(48)])
            score = temporal_stats(moving)
            self.assertGreater(sign * score['rightMinusLeft']['1'], .85)

    def test_capture_sequence_rejects_camera_motion_and_missing_samples(self):
        image = np.zeros((1440, 560, 3), dtype=np.uint8)
        a = (3104, ('fixed',), 100, image)
        b = (3105, ('moved',), 200, image)
        with self.assertRaisesRegex(ValueError, 'Camera changed'):
            stationary_glass([a, b])
        with self.assertRaisesRegex(ValueError, 'Incomplete'):
            stationary_glass([a])

    def test_non_directional_noise(self):
        frames = np.random.default_rng(7531).integers(40, 110, (48, 60, 64), dtype=np.uint8)
        score = temporal_stats(frames)
        self.assertGreater(score['sigma'], 10)
        self.assertLess(max(abs(x) for x in score['rightMinusLeft'].values()), .03)


class OpticalOriginTest(unittest.TestCase):
    @staticmethod
    def surface(first, x, y):
        shape = (510, 410, 1)
        return {'region': (1485, 835, x, y), 'first-hit-depth': np.full(shape, first),
                'depth': np.full(shape, 4.), 'specular-distance': np.full(shape, .125)}

    def test_unobstructed_tilted_exit(self):
        frame = self.surface(.065, 163, 92)
        frame['motion'] = np.zeros((510, 410, 2))
        self.assertTrue(tilted_statistics(frame)['passed'])
        frame['motion'][..., 0] = .04
        self.assertFalse(tilted_statistics(frame)['passed'])
        frame['motion'].fill(0)
        for distance in (0., .000002, .07):
            frame['specular-distance'][100, 56] = distance
            self.assertFalse(tilted_statistics(frame)['passed'])
        frame['specular-distance'][100, 56] = .125
        frame['depth'][505, 249] = .05
        self.assertFalse(tilted_statistics(frame)['passed'])
        with self.assertRaises(ValueError):
            tilted_statistics(self.surface(.065, 232, 92))

    def test_pane_depth_checks_each_side_and_both_caps(self):
        frame = dict(camera=np.array([20.5, 66.6825, .5]), viewAxes=((0, 0, 1), (0, 1, 0), (-1, 0, 0)),
                     region=(3, 3, 0, 0), focal=(.5, .0625), jitter=(0., 0.))
        frame['specular-distance'] = np.full((3, 3, 1), .125)
        first = np.array([[.3175 / 16] * 3, [1 / 32, 1 / 16, 1 / 32], [1 / 32, .6825 / 16, 1 / 32]])
        frame['first-hit-depth'] = first[..., None]
        self.assertTrue(pane_first_surface(frame)['passed'])
        first[1, 2] = .00001
        self.assertFalse(pane_first_surface(frame)['passed'])
        frame['camera'][0] += .01
        with self.assertRaises(ValueError):
            pane_first_surface(frame)

    def test_pane_separates_corner_hits_from_self_hits(self):
        hits = np.full((1, 5, 1), .125)
        frame = dict(camera=np.array([20.5, 66.6825, .5]), viewAxes=((0, 0, 1), (0, 1, 0), (-1, 0, 0)),
                     region=(5, 1, 0, 0), focal=(2., 2.), jitter=(0., 0.),
                     **{'first-hit-depth': np.full_like(hits, 1 / 16), 'specular-distance': hits})
        hits[0, 4] = .00001
        self.assertTrue(pane_first_surface(frame)['passed'])
        hits[0, 2] = .00001
        self.assertFalse(pane_first_surface(frame)['passed'])

    def test_pane_distinguishes_reflected_surface_from_streak(self):
        image = np.zeros((1440, 2560, 3), dtype=np.uint8)
        tint = (43, 63, 12)
        image[340:540, :] = tint
        frame = self.surface(.085, 350, 45)
        stats = pane_statistics(frame, image)
        self.assertEqual((stats['yellowRows'], stats['streakRows']), (200, 0))
        self.assertTrue(stats['passed'])
        # A line just at the edge of the search strip still fails at ten rows.
        y = np.arange(610, 620)
        x = 1975 + np.rint((y - 340) * .368).astype(int) + 37
        image[y, x] = tint
        stats = pane_statistics(frame, image)
        self.assertEqual((stats['yellowRows'], stats['streakRows']), (210, 10))
        self.assertFalse(stats['passed'])
        image[y, x] = 0
        image[1250:1260, :] = tint
        self.assertFalse(pane_statistics(frame, image)['passed'])

    def test_pane_streak_next_to_broad_reflection(self):
        image = np.zeros((1440, 2560, 3), dtype=np.uint8)
        tint = (43, 63, 12)
        y = np.arange(530, 540)
        center = 1975 + np.rint((y - 340) * .368).astype(int)
        image[y[:, None], center[:, None] + np.arange(-112, -37)] = tint
        frame = self.surface(.085, 350, 45)
        self.assertTrue(pane_statistics(frame, image)['passed'])
        image[y, center] = tint
        stats = pane_statistics(frame, image)
        self.assertEqual((stats['isolatedRows'], stats['streakRows']), (0, 10))
        self.assertFalse(stats['passed'])

    def test_pane_streak_and_self_hit(self):
        frame = self.surface(.085, 350, 45)
        image = np.zeros((1440, 2560, 3), dtype=np.uint8)
        self.assertTrue(pane_statistics(frame, image)['passed'])
        frame['specular-distance'][65, 92] = .00001
        self.assertFalse(pane_statistics(frame, image)['passed'])
        frame['specular-distance'][65, 92] = .125
        y = np.arange(430, 1100)
        image[y, (1975 + (y - 340) * .368).astype(int)] = (43, 63, 12)
        self.assertFalse(pane_statistics(frame, image)['passed'])


class CoverageTest(unittest.TestCase):
    def samples(self, ordering):
        return film_statistics([dict(depth=np.full((4, 4), d), luma=np.full((4, 4), 80.), changed=0.)
                                for d in ordering])

    def test_reject_jitter_locked_coverage_despite_correct_means(self):
        film = self.samples([8, 10, 8, 15] * 2)
        self.assertEqual(film['frontFraction'], .5)
        self.assertEqual(film['rearFraction'], .25)
        self.assertEqual(film['alternatingFraction'], 1.)
        self.assertFalse(stochastic_coverage_ok(dict.fromkeys(FILMS, film)))

    def test_pair_order_and_back_sheet(self):
        films = {name: self.samples([8, 15, 15, 8] * 2) for name in FILMS}
        self.assertFalse(stochastic_coverage_ok(films))
        films['alpha-stack'] = self.samples([8, 10, 15, 8] * 2)
        self.assertTrue(stochastic_coverage_ok(films))


class GlassMotionTest(unittest.TestCase):
    def test_normal_incidence_and_reverse_motion(self):
        focal = np.array([525., 525.])
        expected = .125 * focal[0] / (61.5 + 1 / IOR)
        for sign in (-1, 1):
            shift = slab_motion(np.zeros((1, 2)), np.array([sign * .125, 0]), focal)
            np.testing.assert_allclose(shift[0], [-sign * expected, 0], atol=1e-7)

    def test_oblique_ray_bent_at_both_interfaces(self):
        # Start from known incident and previous angles, then recover the camera
        # translation using Snell on each face, independently of the solver.
        def position(angle):
            return 61.5 * np.tan(angle) + np.tan(np.arcsin(np.sin(angle) / IOR))

        a, b = .32, .322
        delta = np.array((position(b) - position(a), 0))
        result = slab_motion(np.array([[np.tan(a), 0]]), delta, 525)
        np.testing.assert_allclose(result[0], [(np.tan(a) - np.tan(b)) * 525, 0], atol=1e-8)

    def test_reject_still_camera_and_missing_glass(self):
        camera = np.array((1., 96.62, .5))
        frame = dict(camera=camera, previous=camera, focal=525, jitter=(0., 0.),
                     region=(1485, 835, 624, 351), motion=np.zeros((133, 237, 2)))
        frame['first-hit-depth'] = np.zeros((133, 237, 1))
        with self.assertRaisesRegex(ValueError, 'camera'):
            strafe_error(frame)
        frame['previous'] = camera - (.125, 0., 0.)
        with self.assertRaisesRegex(ValueError, 'glass'):
            strafe_error(frame)
        frame['first-hit-depth'].fill(47.5)
        self.assertGreater(np.median(strafe_error(frame)), 1.)

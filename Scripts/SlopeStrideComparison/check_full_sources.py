"""Independent balance checks using small, deliberately mismatched recordings."""
import math
import unittest

from full_sources import sample_time, validate


def sample(player, weight, original, **fields):
    source = dict(player=player, clip='/Test/Shared', pw=weight, sw=1., w=weight,
                  curve='FootSupportBalance', time=.25, shiftedTime=.25,
                  delta=.125, hz=24, length=1., loop=1,
                  value=original, ref=original, shifted=original, refShifted=original)
    return {**source, **fields}


def pose(*sources, raw=.5, direct=.5, used=.5):
    return dict(sources=list(sources), balance=raw, direct=direct, used=used,
                rebuilt=raw, validcurve=1)


class BalanceSources(unittest.TestCase):
    def test_adjacent_frames_after_many_loops(self):
        clip = sample(1,1.,.5,hz=30,delta=.375)
        self.assertAlmostEqual(sample_time(clip,9007199254740990.,'clip'),.25)
        self.assertAlmostEqual(sample_time(clip,9007199254740991.,'clip'),.25+1/30)
        self.assertAlmostEqual(sample_time(clip,9007199254740991.,'game'),.875)

    def test_contributions(self):
        frame = pose(sample(0, .4, .75), sample(1, .2, -.75),
                     sample(2, .2, 0), sample(3, .2, 0, curve=''),
                     raw=.15, direct=.1875, used=.1875)
        validate([frame], 0, 'direct', False)
        frame['sources'][2]['curve'] = ''
        with self.assertRaisesRegex(ValueError, 'direct'):
            validate([frame], 0, 'direct', False)

    def test_rounding_at_loop_boundary(self):
        source = sample(1,1.,.5,time=.14732813835144043,length=1.1333333253860474,hz=30,shiftedTime=0.)
        validate([pose(source)],29.580155611038204,'clip',False)
        source['loop'] = 0
        with self.assertRaisesRegex(ValueError,'sampling time'):
            validate([pose(source)],29.580155611038204,'clip',False)

    def test_legacy_and_zero(self):
        fallback = sample(0, .5, 1, curve='BodyPosition')
        frame = pose(fallback, sample(1, .5, 0), raw=0)
        validate([frame], 0, 'direct', False)
        frame['sources'][1]['curve'] = ''
        frame.update(rebuilt=.5, balance=.5, used=1, direct=1)
        validate([frame], 0, 'direct', False)
        fallback.update(curve='', value=0, ref=0, shifted=0, refShifted=0)
        frame.update(rebuilt=0, balance=0, used=0, direct=0, validcurve=0)
        validate([frame], 0, 'direct', False)
        with self.assertRaisesRegex(ValueError, 'availability'):
            validate([{**frame, 'validcurve': 1}], 0, 'direct', False)

    def test_clocks(self):
        for clock, frames, delta, loop, expected in (
                ('clip', 1.5, .125, 1, .3125), ('game', 1.5, .125, 1, .4375),
                ('game', -1.5, .25, 1, .875), ('game', 2.5, -.125, 1, .9375),
                ('clip', 29., -.125, 1, 1/24), ('clip', 29., -.125, 0, 0.),
                ('clip', -29., -.125, 0, 1.), ('game', 1.e100, .25, 1, .25)):
            with self.subTest(clock=clock, frames=frames, delta=delta, loop=loop):
                s = sample(1, 1, .5, delta=delta, loop=loop, shiftedTime=expected, shifted=.6, refShifted=.6)
                validate([pose(s, used=.6)], frames, clock, False)
                s['shiftedTime'] += 1.e-5
                with self.assertRaises(ValueError):
                    validate([pose(s, used=.6)], frames, clock, False)

    def test_pause_and_zero(self):
        s = sample(1, 1, .5, time=1., shiftedTime=1., delta=0.)
        validate([pose(s)], -8., 'clip', False)
        s['delta'] = .125
        validate([pose(s)], 0., 'game', False)
        s.update(shifted=.500001, refShifted=.500001)
        with self.assertRaisesRegex(ValueError, 'stationary'):
            validate([pose(s)], 0., 'clip', False)

    def test_bad_evidence(self):
        for updates in (dict(w=.8), dict(sw=.8, w=.8), dict(hz=0), dict(delta=math.nan),
                        dict(value=math.inf), dict(ref=.51), dict(refShifted=.51), dict(curve='bad')):
            with self.subTest(updates=updates), self.assertRaises(ValueError):
                validate([pose(sample(1, 1., .5, **updates))], 0, 'raw', False)
        frame = pose(sample(0, 1., .5))
        for updates in (dict(sources=[]), dict(sources=frame['sources'] * 2),
                        dict(used=.6), dict(direct=.6), dict(rebuilt=.6), dict(balance=.6)):
            with self.subTest(updates=updates), self.assertRaises(ValueError):
                validate([{**frame, **updates}], 0, 'raw', False)

    def test_steady_extrema_and_clock_continuity(self):
        left = pose(sample(0, 1., -1.0001), raw=-1.0001, direct=-1., used=-1.)
        s = sample(0, 1., 1., time=.375, shiftedTime=.375)
        right = pose(s, raw=1., direct=1., used=1.)
        validate([left, right], 0, 'direct', True)
        with self.assertRaisesRegex(ValueError, 'extrema'):
            validate([left], 0, 'direct', True)
        s['delta'] = .13
        with self.assertRaisesRegex(ValueError, 'discontinuous'):
            validate([left, right], 0, 'direct', True)


if __name__ == '__main__':
    unittest.main()

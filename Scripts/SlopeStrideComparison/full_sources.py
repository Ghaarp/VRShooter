"""Check recorded Unreal player contributions and clocks before pose comparison."""
import math
from fractions import Fraction

from report import require

NUMBERS = 'pw sw w time shiftedTime delta length hz value shifted ref refShifted'.split()
TRACKS = ('FootSupportBalance', 'BodyPosition')


def sample_time(source, offset, clock):
    start, length, delta = source['time'], source['length'], source['delta']
    if not offset or not delta or not length:
        return start
    step = Fraction(delta) if clock == 'game' else (1 if delta>0 else -1) / Fraction(source['hz'])
    at = Fraction(start) + Fraction(offset) * step
    if not source['loop']:
        return float(min(length,max(0,at)))
    return float(at % Fraction(length))


def mix(sources, key):
    weight = sum(s['w'] for s in sources)
    value = sum(s['w'] * s[key] for s in sources)
    return min(1, max(-1, value / weight)) if weight else 0.


def check_frame(frame, offset, clock, previous):
    samples = frame['sources']
    require(isinstance(samples, list) and samples, 'missing source records')
    players, seen, times = {}, set(), {}
    for s in samples:
        require(isinstance(s, dict) and isinstance(s['clip'], str) and s['clip']
                and type(s['player']) is int and s['player'] >= 0
                and s['curve'] in ('', *TRACKS) and s['loop'] in (0, 1)
                and all(type(s[k]) in (int, float) and math.isfinite(s[k]) for k in NUMBERS),
                'invalid source record')
        player, clip = s['player'], s['clip']
        t, length = s['time'], s['length']
        identity = player, clip, t
        require(identity not in seen, 'duplicate player sample')
        seen.add(identity)
        pw, sw = players.get(player, (s['pw'], 0))
        require(0 < pw <= 1.00001 and pw == s['pw'] and 0 < s['sw'] <= 1
                and math.isclose(s['w'], pw * s['sw'], rel_tol=1e-12), 'invalid source contribution')
        players[player] = pw, sw + s['sw']
        require(s['hz'] > 0 and 0 <= t <= length and 0 <= s['shiftedTime'] <= length, 'invalid clip clock')
        error = s['shiftedTime'] - sample_time(s, offset, clock)
        if s['loop'] and length and offset and s['delta']:
            error = math.remainder(error, length)
        require(abs(error) < 1e-9, 'wrong sampling time')
        if not s['curve']:
            require(not any(s[k] for k in ('value', 'shifted', 'ref', 'refShifted')), 'value without curve')
            continue
        if not offset or not s['delta']:
            require(t == s['shiftedTime'] and s['value'] == s['shifted'], 'stationary sample changed')
        require(abs(s['value'] - s['ref']) <= .001 and abs(s['shifted'] - s['refShifted']) <= .001,
                'authored curve mismatch')
        if previous is not None:
            key = player, clip
            if key in previous:
                error = previous[key] + s['delta'] - t
                if s['loop'] and length:
                    error = math.remainder(error, length)
                require(abs(error) < 2e-6, 'discontinuous source clock')
            times[key] = t
    require(all(abs(sw - 1) <= .001 for pw, sw in players.values())
            and abs(sum(pw for pw, sw in players.values()) - 1) <= .001
            and abs(sum(s['w'] for s in samples) - 1) <= .001, 'incomplete pose weights')
    authored = [s for s in samples if s['curve']]
    require(frame['validcurve'] == bool(authored), 'incorrect curve availability')
    primary = [s for s in authored if s['curve'] == TRACKS[0]]
    raw = sum(s['w'] * s['value'] for s in primary or authored)
    require(abs(raw - frame['rebuilt']) < 1e-9 and abs(raw - frame['balance']) <= .001,
            'raw curve reconstruction mismatch')
    direct = mix(authored, 'value')
    require(abs(frame['direct'] - direct) < 1e-9 and abs(direct - mix(authored, 'ref')) <= .001,
            'direct curve mismatch')
    shifted = mix(authored, 'shifted')
    require(abs(shifted - mix(authored, 'refShifted')) <= .001, 'shifted curve mismatch')
    expected = frame['balance'] if clock == 'raw' else direct if clock == 'direct' else shifted
    require(abs(frame['used'] - expected) < 1e-9, 'incorrect selected balance')
    return times


def validate(frames, offset, clock, steady):
    require(frames and clock in ('raw', 'direct', 'game', 'clip') and (callable(offset) or math.isfinite(offset))
            and (not offset or clock in ('game', 'clip')), 'invalid source request')
    previous = {}
    for index, frame in enumerate(frames):
        try:
            shift = offset(frame) if callable(offset) else offset
            require(math.isfinite(shift), 'nonfinite frame offset')
            previous = check_frame(frame, shift, clock, previous if steady else None)
        except (ValueError, KeyError, TypeError, ArithmeticError) as error:
            raise ValueError(f'{clock} frame {index}: {error}') from error
    if steady:
        # A delay can move a peak outside the window. Only the current forward cycles guarantee both extrema.
        require(min(f['direct'] for f in frames) <= -.999 and max(f['direct'] for f in frames) >= .999,
                f'{clock} direct missing balance extrema')

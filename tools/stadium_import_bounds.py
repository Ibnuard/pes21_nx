"""Shared source-to-UE bounds validation; compatible with UE4.22 Python 2.7."""
import math


def validate_import_bounds(profile, extent, origin):
    if (len(extent) != 3 or len(origin) != 3 or
            any(math.isnan(v) or math.isinf(v) for v in list(extent)+list(origin))):
        raise ValueError('Nonfinite or malformed imported mesh bounds')
    arena = profile.get('authored_mini_arena')
    if arena is not None:
        if (profile.get('key') != 'MiniSoccer' or arena.get('schema') != 1 or
                arena.get('crowd') is not False or arena.get('collision') is not False or
                arena.get('native_pitch_retained') is not True):
            raise ValueError('Invalid authored Mini Soccer arena contract')
        dimensions = arena.get('dimensions_m', {})
        length, width = dimensions.get('length', 0), dimensions.get('width', 0)
        if not (35 <= length <= 90 and 25 <= width <= 60):
            raise ValueError('Unsupported authored Mini Soccer field dimensions')
        # Compact court height plus the very cheap exterior floor. The separate
        # scale/origin comparison below still proves the full FBX coordinate map.
        if arena.get('scenery_revision') in (130,131):
            environment = arena.get('environment', {})
            ground = environment.get('ground_half_extent_m', 0)
            clear = environment.get('camera_clear_radius_m', 0)
            horizon = environment.get('horizon_start_m', 0)
            if not (200 <= ground <= 500 and 100 <= clear < horizon < ground and
                    horizon >= clear+10 and environment.get('track_lanes') == 4):
                raise ValueError('Invalid open Mini Soccer environment contract')
            city_radius = environment.get('city_radius_m')
            city_height = environment.get('city_height_m')
            if city_radius is not None and not (horizon < city_radius < ground and
                    25 <= city_height <= 60 and environment.get('city_aspect') == 3 and
                    environment.get('city_repeats') == 8):
                raise ValueError('Invalid distant Mini Soccer city contract')
            valid_envelope = (abs(extent[0]-ground*100)<5 and abs(extent[1]-ground*100)<5
                              and 150 < extent[2] < (3100 if city_radius is not None else 1500))
        else:
            valid_envelope = (3500 < extent[0] <= 12500 and 2500 < extent[1] <= 12500
                              and 150 < extent[2] < 600)
    else:
        valid_envelope = (5500 < extent[0] < 35000 and 3600 < extent[1] < 35000
                          and 500 < extent[2] < 12000)
    bounds = profile['blender_bounds']
    expected_extent = [(bounds[1][i]-bounds[0][i])*50 for i in range(3)]
    expected_origin = [(bounds[1][i]+bounds[0][i])*50 for i in range(3)]
    expected_origin[1] *= -1
    if (not valid_envelope or
            any(abs(a-b)>max(5.,abs(b)*.002) for a,b in zip(extent,expected_extent)) or
            any(abs(a-b)>5. for a,b in zip(origin,expected_origin))):
        raise ValueError('Unexpected imported centimetre scale or axes')

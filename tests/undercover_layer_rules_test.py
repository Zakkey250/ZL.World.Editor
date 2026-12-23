import json
from pathlib import Path
from tempfile import TemporaryDirectory
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'loader'))
from undercover_layer_rules import barrier_mask, barrier_ranges


class UndercoverBarrierLayersTest(unittest.TestCase):
    def test_native_wall_batch_keeps_only_race_models(self):
        # An existing native batch can share both layer and texture across
        # concrete scenery and race barriers. Only the race models follow it.
        names = [
            'XWU_RTCONCRETEBARRIERC_1A_00',
            'XWU_YELLOWRACEBARRIER8M_1A_00',
            'CU_D1_GUARDRAIL_35_CHOP_D87_R0_DEINST1_D87',
            'XWU_YELLOWRACEBARRIER4M_1A_00',
            'XWU_RTBARBEDCHAINLINK_1A_00',
            'XWU_YELLOWBARRIER_1A_00',
        ]
        runs = [dict(Name=name, Texture=10, Layer='BarrierWalls', FirstFace=i, Faces=1)
                for i, name in enumerate(names)]
        runs.append(dict(Name='XOU_COLLISIONSIGNB_1A_00', Texture=10, Layer='Props', FirstFace=0, Faces=1))
        runs.append(dict(Name='An event-only barrier', Texture=10, Layer='RaceBarriers', FirstFace=0, Faces=1))
        with TemporaryDirectory() as folder:
            mesh = Path(folder) / 'page.mesh'
            mesh.with_suffix('.models.json').write_text(json.dumps(runs), encoding='utf-8')
            ranges = barrier_ranges(mesh)
            self.assertEqual(barrier_mask(ranges, 11, 10, len(names)).tolist(),
                             [False, True, False, True, False, True])
            self.assertEqual(barrier_mask(ranges, 3, 10, 1).tolist(), [False])
            self.assertEqual(barrier_mask(ranges, 9, 10, 1).tolist(), [True])


if __name__ == '__main__':
    unittest.main()

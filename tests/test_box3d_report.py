"""Exercise the physics report without game data."""
import importlib.util
import unittest
from pathlib import Path

TOOL = Path(__file__).resolve().parents[1] / 'tools/box3d-report.py'
spec = importlib.util.spec_from_file_location('box3d_report', TOOL)
report = importlib.util.module_from_spec(spec)
spec.loader.exec_module(report)


def line(tick, active, ms, blasts=0, ground=0):
    return (f'[info] [core] Box3D tick={tick} active={active} awake={active} building={active // 2} '
            f'created=0 retired=0 hits={ground + 1} ground={ground} blasts={blasts} dropped=0 '
            f'invalid=0 limited=0 standing=2 steps=1 floor=0.0 ms={ms}')


class Box3DReport(unittest.TestCase):
    def test_budget_and_active_costs(self):
        rows = list(report.records(['other game log', line(11, 0, 15), line(12, 160, 1, 4, 2),
                                    line(13, 80, .4, 4, 3)]))
        text = '\n'.join(report.summarize(rows))
        self.assertIn('active=160 building=80', text)
        self.assertIn('ground=5 blasts=8', text)
        self.assertIn('2 active updates', text)
        self.assertIn('peak=1.000 ms', text)
        report.check_range(rows)

    def test_incomplete_or_out_of_budget(self):
        row, = report.records([line(11, 64, 1, 8, 2)])
        for change in ({'dropped': 1}, {'ground': 0}, {'blasts': 7}, {'standing': 0},
                       {'building': 65}, {'steps': 5}, {'created': 81}, {'active': 161}):
            with self.subTest(change), self.assertRaises(ValueError):
                report.check_range([dict(row, **change)])

    def test_incomplete_logs(self):
        for lines in ([], ['Box3D tick=11 active=1'], [line(11, 2, 'nan')], [line(12, -1, 1)]):
            with self.subTest(lines), self.assertRaises(ValueError):
                list(report.summarize(list(report.records(lines))))


if __name__ == '__main__':
    unittest.main()

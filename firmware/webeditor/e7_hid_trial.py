"""Create a separate RM-626 ROFS editor project for an offline HID trial."""
import argparse
from hashlib import sha256
from pathlib import Path
import shutil
import zipfile

import server
from e7hid import REL, trial_catalog

SOURCE = '153558fb1be3b1e9d45dac4f9942114f101f801dcf1c8bb0d7543bd0ad7b6d74'
def build(name):
    source, = (Path(server.WS)/'reborn-mod-12-09/out').glob('*.zip')
    if sha256(source.read_bytes()).hexdigest() != SOURCE:
        raise ValueError('Expected the verified reborn-mod-12-09 build')
    project = server.Project(name, must=False)
    Path(project.d).mkdir(exist_ok=False)
    copy = Path(project.d)/'input.zip'
    shutil.copyfile(source, copy)
    server.create_project(project, str(copy), source.name, 'Offline HID trial from ' + source.name)
    part = project.part('rofs1')
    catalog = Path(part.disk(REL))
    catalog.write_bytes(trial_catalog(catalog.read_bytes()))
    result = server.build_project(project, {})
    if not result['ok'] or [(p['id'],p['changes']) for p in result['parts']
                            if p['rebuilt']] != [('rofs1', 1)]:
        raise ValueError(result)
    output = Path(project.out)/result['output']['name']
    with zipfile.ZipFile(source) as before, zipfile.ZipFile(output) as after:
        changed = {n for n in before.namelist() if before.read(n) != after.read(n)}
        if changed != {part.info['fpsx'], project.meta['vpl']}:
            raise ValueError(changed)
    print('Changed archive members:', sorted(changed))
    print('Experimental only. No hardware verification.')
    print(sha256(output.read_bytes()).hexdigest(), output)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('new_project')
    build(parser.parse_args().new_project)

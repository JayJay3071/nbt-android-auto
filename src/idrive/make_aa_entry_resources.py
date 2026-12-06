"""Build the local NbtAndroidAuto plugin package (XML, manifest, text/image zips). Never installs anything.
Usage: python make_aa_entry_resources.py <output-dir>   (libNbtAndroidAuto.so is built separately in the QNX VM)
Text ids 2..9 are the status lines the plugin switches between (aa_entry_plugin.cpp kTxt*)."""
from pathlib import Path
import shutil
import sys
import zipfile
import xml.etree.ElementTree as ET

source = Path(__file__).resolve().parent
output = Path(sys.argv[1]).resolve()
output.mkdir(parents=True, exist_ok=True)
for name in ('NbtAndroidAuto.xml', 'NbtAndroidAuto.manifest', 'NbtCarPanel.xml', 'NbtCarPanel.manifest'):
    ET.parse(source / name)
    shutil.copyfile(source / name, output / name)
# Car Panel: a fault code's details, pages 600..615 (one per line of page 12/14, 16 labels each on models 240..255)
detail = ''.join('      <hmiState id="%d" parentId="12" textModel="49" text="Fault codes"><components>%s</components>'
                 '</hmiState>\n' % (600 + s, ''.join('<label id="%d" model="%d" text=""/>' % (300 + 16 * s + k, 240 + k)
                                                     for k in range(16))) for s in range(16))
carpanel = (output / 'NbtCarPanel.xml').read_text(encoding='utf-8').replace('    </hmiStates>', detail + '    </hmiStates>')
(output / 'NbtCarPanel.xml').write_text(carpanel, encoding='utf-8')
ET.fromstring(carpanel)
# keep every line short: the page shows about 25 characters per line (car 2026-11-08)
ENGLISH = {
    1: 'Android Auto',
    2: 'Connect phone via USB',
    3: 'No phone connected',
    4: 'Starting ...',
    5: 'Device connected',
    6: 'Reconnect the phone',
    7: 'Unsupported device',
    8: 'Service not running',
    9: 'Connect only the phone',
    10: 'Picture mode',
    11: 'Split screen',
    12: 'Full width',
    13: 'Tip: 16:9 + split screen',
    14: 'Widescreen: a bit softer',
    15: 'To switch: unplug phone',
    16: 'Split screen (active)',
    17: 'Full width (active)',
    18: 'Picture mode saved',
    19: 'Restart service',
    20: 'Service restarting',
    21: 'Restart system',
    22: 'Restart the head unit now?',
    23: 'Restart now',
    24: 'Restarting ...',
    25: 'Not yet: 30 s after boot',
    26: 'Restart already running',
    27: 'Open the page again',
    28: 'Gateway not reachable',
    29: 'Reset refused by the unit',
    30: 'No answer from gateway',
    31: 'Start at boot: on',
    32: 'Start at boot: off',
    33: 'Setting saved',
    34: 'Start at boot',
    35: 'Show widget at startup: on',
    36: 'Show widget at startup: off',
    37: 'Show widget at startup',
    38: 'Decoder: Software',
    39: 'Decoder: Hardware',
    40: 'Decoder',
    41: 'Widget size: Full width',
    42: 'Widget size: Small',
    43: 'Widget size: Trip only',
    44: 'Widget size: Car only',
    45: 'Widget size',
    46: 'Please restart the system',
    47: 'Version: dev build',   # replaced by installer/make_payload.py with the package version
    48: 'Open Android Auto',
    49: 'Stop Android Auto',
    50: 'Android Auto stopped',
    51: 'Show logs ...',
    52: 'Logs',
    53: 'Restart the NBT first',
    54: 'Song on HUD: on',
    55: 'Song on HUD: off',
    56: 'Song on HUD',
    57: 'Install update from phone',
    58: 'Update from phone',
}
languages = ['de', 'en-UK', 'en-US', 'es-US', 'es-ES', 'fr-FR', 'fr-CA', 'it', 'pt', 'ru']
with zipfile.ZipFile(output / 'NbtAndroidAuto_ALL_Texts.zip', 'w', zipfile.ZIP_DEFLATED) as archive:
    for language in languages:
        body = '100000=' + language + '\n' + ''.join('%d=%s\n' % (k, v) for k, v in sorted(ENGLISH.items()))
        archive.writestr(language + '.txt', body)
with zipfile.ZipFile(output / 'NbtAndroidAuto_ALL_Images.zip', 'w'):
    pass
# the Car Panel app (car_panel_plugin.cpp): only its title, the lines are dynamic text
with zipfile.ZipFile(output / 'NbtCarPanel_ALL_Texts.zip', 'w', zipfile.ZIP_DEFLATED) as archive:
    for language in languages:
        archive.writestr(language + '.txt', '100000=' + language + '\n1=Car Panel\n2=Fault codes ...\n3=Read fault codes\n'
                         '4=Clear all fault codes ...\n5=Clear the fault memory of all control units?\n6=Clear now\n'
                         '7=Fault codes\n')
with zipfile.ZipFile(output / 'NbtCarPanel_ALL_Images.zip', 'w'):
    pass
print('Local package resources created:', output)

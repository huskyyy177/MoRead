"""One-shot test selection or a private, local document corpus. No automatic retries."""
import argparse
import json
import os
from pathlib import Path, PureWindowsPath
import re
import stat
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
REQUIRED = {
    'moread_tests', 'moread_regressions', 'moread_ui_tests', 'moread_editing_tests',
    'moread_format_tests', 'moread_study_tests', 'moread_desktop_tests', 'moread_typography_tests',
    'moread_exchange_tests', 'moread_sdk_contract', 'moread_pdf_tests', 'moread_publication_tests',
    'moread_inspection_tests', 'moread_inspection_formats', 'moread_inspection_native',
    'moread_review_workflows', 'moread_document_policy', 'moread_archive_sources',
    'moread_archive_decision', 'moread_ocr_tests', 'moread_corpus',
}
FORMATS = set('EPUB PDF MOBI AZW3 TXT FB2 DOCX MARKDOWN HTML CBZ CBR CB7 DJVU CHM XPS KFX'.split())


def require(value, message):
    if not value:
        raise ValueError(message)


def native_environment():
    env = os.environ.copy()
    env.update(QT_QPA_PLATFORM='offscreen', QT_QUICK_BACKEND='software')
    if sys.platform == 'win32':
        env.setdefault('QT_QPA_FONTDIR', str(Path(os.environ.get('SystemRoot',r'C:\Windows')) / 'Fonts'))
    return env


def inventory(args):
    command = ['ctest', '--test-dir', str(args.build)]
    if args.config:
        command.extend(['-C', args.config])
    record = subprocess.run(command + ['--show-only=json-v1'], check=True, stdout=subprocess.PIPE)
    available = {}
    for entry in json.loads(record.stdout)['tests']:
        name = entry['name']
        if not name.startswith('moread_'):
            continue
        props = {p['name']: p['value'] for p in entry.get('properties', [])}
        labels = set(props.get('LABELS', []))
        require(name not in available and 'compatibility' in labels, 'Unlabelled/duplicate test: ' + name)
        available[name] = labels
        if args.strict:
            exe = entry.get('command', [None])[0]
            require(exe and Path(exe).is_file() and not props.get('DISABLED'), 'Not built/enabled: ' + name)
    if args.strict:
        require(REQUIRED <= available.keys(), 'Missing Windows suites: ' + ', '.join(sorted(REQUIRED-available.keys())))
    known = set().union(*available.values())
    bad = set(args.suite)-known
    require(not bad, 'Unknown suite: ' + ', '.join(sorted(bad)))
    chosen = [n for n, labels in available.items() if not args.suite or labels.intersection(args.suite)]
    require(chosen, 'No registered MoRead tests')
    for name in chosen:
        print(f'{name:30}', ', '.join(sorted(available[name]-{'compatibility'})))
    print(f'{len(chosen)} test programs selected.', flush=True)
    if args.list:
        return 0
    report = args.build / 'compatibility-results.xml'
    regex = '^(' + '|'.join(re.escape(n) for n in chosen) + ')$'
    return subprocess.run(command + ['-R', regex, '--no-tests=error', '--output-on-failure',
                          '--output-junit', str(report)], env=native_environment()).returncode


def validate_cases(source, base):
    require(source.stat().st_size <= 2 << 20, 'Corpus manifest exceeds 2 MiB')
    obj = json.loads(source.read_text(encoding='utf-8-sig'))
    require(isinstance(obj, dict) and set(obj) == {'schema', 'cases'} and
            obj['schema'] == 'moread/corpus-1', 'Expected moread/corpus-1')
    require(isinstance(obj['cases'], list) and 1 <= len(obj['cases']) <= 2000, 'Expected 1 to 2000 cases')
    require(base.is_dir() and not str(base).startswith(('\\\\', '//')), 'Use a local corpus root')
    identifiers, files, cases = set(), set(), []
    for i, case in enumerate(obj['cases'], 1):
        error = f'Invalid or duplicate case #{i}'
        require(isinstance(case, dict) and not set(case)-{
            'id','path','format','layout','state','minUnits','maxUnits','minOutline','requireAssets'}, error)
        tag = case.get('id')
        require(isinstance(tag,str) and re.fullmatch('[a-z][a-z0-9_-]{0,47}',tag) and tag not in identifiers, error)
        identifiers.add(tag)
        require(case.get('format') in FORMATS and case.get('state') in ('open','locked','rejected'), error)
        if case['state'] == 'open':
            require(case.get('layout') in ('fixed','flow'), error)
        else:
            require(not set(case)-{'id','path','format','state'}, error)
            require(case['state'] != 'locked' or case['format'] == 'PDF', error)
        for key in ('minUnits','maxUnits','minOutline'):
            if key in case:
                require(type(case[key]) is int and 0 <= case[key] <= 1000000, error)
        require(case.get('maxUnits',1000000) >= case.get('minUnits',1) and
                type(case.get('requireAssets',False)) is bool, error)
        if case.get('requireAssets'):
            require(case['format'] in ('EPUB', 'HTML', 'MARKDOWN'),
                    f'Case #{i}: requireAssets is supported for EPUB, HTML and MARKDOWN only')
        path = case.get('path')
        require(isinstance(path,str) and path and not PureWindowsPath(path).anchor and ':' not in path
                and '..' not in PureWindowsPath(path).parts and '\x00' not in path, error)
        item = base
        for segment in PureWindowsPath(path).parts:
            item = item / segment
            require(not item.is_symlink() and not (getattr(item.stat(),'st_file_attributes',0) &
                                                    stat.FILE_ATTRIBUTE_REPARSE_POINT), error)
        item = item.resolve(strict=True)
        require(item.is_relative_to(base) and item.is_file() and item.stat().st_size <= 2 << 30, error)
        info = item.stat()
        identity = (info.st_dev,info.st_ino) if info.st_ino else str(item).casefold()
        require(identity not in files, error)
        files.add(identity)
        cases.append((case,item))
    return cases


def check(case, probe, item, timeout):
    # Only non-content fields are sent back to the console and JUnit log.
    try:
        task = subprocess.run([str(probe),str(item)], env=native_environment(), timeout=timeout,
                              stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        if task.returncode:
            return 'probe-error'
        result = json.loads(task.stdout)
    except subprocess.TimeoutExpired:
        return 'timeout'
    except (ValueError,OSError):
        return 'probe-unavailable'
    if not isinstance(result,dict):
        return 'invalid-reply'
    if result.get('state') == 'probe-error':
        return 'probe-error'
    for name in ('format','state','layout'):
        if name in case and result.get(name)!=case[name]:
            return 'different-' + name
    if case['state']!='rejected' and result.get('isolated') is not True:
        return 'not-isolated'
    if case['state']=='open':
        units = result.get('units')
        if type(units) is not int or not case.get('minUnits',1) <= units <= case.get('maxUnits',1000000):
            return 'unit-count'
        outline = result.get('outline')
        if 'minOutline' in case and (type(outline) is not int or outline < case['minOutline']):
            return 'outline'
        if case.get('requireAssets') and result.get('missingAssets') is not False:
            return 'missing-assets'
    return 'pass'


def corpus(args):
    require(not args.suite, '--corpus is separate from --suite')
    cases = validate_cases(args.corpus, (args.root or args.corpus.parent).resolve(strict=True))
    probe = args.probe or (args.build / 'moread_corpus_probe.exe')
    if not args.list:
        require(probe.is_file(), 'Build the Windows reader worker and moread_corpus_probe first.')
    failed = 0
    for case,item in cases:
        status = 'listed' if args.list else check(case, probe.resolve(), item, args.timeout)
        print(f"{case['id']:28} {case['format']:9} {status}",flush=True)
        failed += status not in ('pass','listed')
    print(f'{len(cases)} samples, {failed} failures.' if not args.list else f'{len(cases)} samples listed.')
    return int(failed>0)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build',type=Path,default=ROOT/'build')
    parser.add_argument('--config',help='CMake multi-config configuration')
    parser.add_argument('--suite',action='append',default=[],help='Select a label. Multiple labels form a union.')
    parser.add_argument('--strict',action='store_true',help='Require all Windows release test programs')
    parser.add_argument('--list',action='store_true',help='List only, do not launch tests or open samples')
    parser.add_argument('--corpus',type=Path,help='Only check documents named in this local JSON manifest')
    parser.add_argument('--root',type=Path,help='Corpus root. Defaults to the manifest directory')
    parser.add_argument('--probe',type=Path,help='Path to the Windows compatibility host')
    parser.add_argument('--timeout',type=int,default=45,help='Seconds per corpus file (1-600)')
    args = parser.parse_args()
    args.build = args.build.resolve()
    try:
        require(1 <= args.timeout <= 600,'Invalid timeout')
        if args.corpus:
            require(not args.strict, '--strict applies to test registration only')
            return corpus(args)
        require(not args.probe and not args.root, '--root and --probe require --corpus')
        return inventory(args)
    except OSError:
        print('Cannot access the requested local file or tool.', file=sys.stderr)
    except (ValueError,TypeError,subprocess.CalledProcessError) as error:
        print(str(error),file=sys.stderr)
    return 2


if __name__ == '__main__':
    raise SystemExit(main())

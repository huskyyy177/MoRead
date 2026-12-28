"""Line-framed protocol. Input names are opaque read-only handles, never paths."""
import base64
import contextlib
import json
import msvcrt
import os
import sys
import time

inp, out = sys.stdin.buffer, sys.stdout.buffer
sys.stdout = sys.stderr
LIMIT = 16 << 20
inspection = None


def receive():
    line = inp.readline(LIMIT + 1)
    if not line:
        raise EOFError
    if len(line) > LIMIT or line[-1:] != b'\n':
        raise ValueError("Request limit")
    return json.loads(line)


def send(**packet):
    line = json.dumps(packet, ensure_ascii=False, separators=(',', ':'), allow_nan=False).encode()
    if len(line) > LIMIT:
        raise ValueError('Report limit')
    out.write(line + b'\n')
    out.flush()


def timestamp(request):
    send(query=base64.b64encode(request).decode('ascii'))
    return base64.b64decode(receive()['reply'],validate=True)


def dispatch(request):
    global inspection
    last = 0
    def progress(index,count):
        nonlocal last
        if time.monotonic() - last > .10 or index == count:
            send(current=index, count=count)
            last = time.monotonic()

    with contextlib.ExitStack() as stack:
        files = {}
        for key, handle in request.pop('files', {}).items():
            fd = msvcrt.open_osfhandle(int(handle),os.O_RDONLY | os.O_BINARY)
            files[key] = stack.enter_context(os.fdopen(fd,'rb'))
        op = request['op']
        if op == 'inspectEvidence':
            from inspector import accept_evidence
            if files or inspection is not None or set(request) != {'op', 'lines'}:
                raise ValueError('Invalid evidence request')
            result, data = {'accepted': accept_evidence(request['lines'])}, None
        elif op == 'inspect':
            from inspector import inspect
            if set(files) not in ({'source'}, {'source', 'certificate'}) or inspection is not None:
                raise ValueError('Invalid inspection request')
            inspection = inspect(files, request, progress)
            result, data = inspection.report(), None
        elif op in ('inspectPage', 'inspectText', 'inspectUnits', 'inspectFormat', 'inspectVision', 'inspectInks', 'inspectDetail'):
            if (files and (op!='inspectPage' or set(files)!={'proof'})) or inspection is None:
                raise ValueError('Inspection session unavailable')
            if op == 'inspectPage':
                result = inspection.preview(request['page'], request.get('edge', 1200), request.get('plate', ''),
                                            request.get('toggled', ()), files.get('proof'),request.get('proofSettings'))
                data = None
            elif op == 'inspectDetail':
                from inspect_pdf import object_detail
                result, data = object_detail(inspection, request['page'], request['index'], request['part']), None
            elif op == 'inspectInks':
                from inspect_pdf import measure_inks
                result, data = measure_inks(inspection, request['page']), None
            elif op == 'inspectVision':
                result, data = inspection.visual_signals(request['page'], request.pop('lines')), None
            elif op == 'inspectUnits':
                if request.get('editing') is True:
                    from reading_copy import arranged
                    units = arranged(inspection,request.get('confirmed'),request.get('excluded'))
                else:
                    units = inspection.passages(request.get('confirmed'),request.get('excluded'))
                result, data = {'units': units, 'filtered': True}, None
            elif op == 'inspectFormat':
                from reading_copy import build_copy
                kind = request['kind']
                data = build_copy(inspection, kind, request.get('language', 'zh'), request.get('confirmed'),
                                  request.get('edits'),request.get('excluded'))
                result = {'filtered': True, 'kind': kind}
            else:
                result, data = {'filtered': True}, inspection.export_text(request.get('confirmed'),request.get('excluded'))
        elif op in ('nativeRedact','nativeArchive'):
            from native_pdf import transform, Rejected
            try:
                result, data = transform(files, request, progress)
            except Rejected as err:
                send(error=str(err))
                return
        elif op in ('lta','stamp'):
            import asyncio
            import trust
            source = files.pop('source')
            extras = {}
            total = 0
            for name, file in files.items():
                raw = file.read((32 << 20) + 1)
                total += len(raw)
                if not raw or len(raw) > (32 << 20) or total > (64 << 20):
                    raise ValueError('Invalid validation material size')
                extras[name] = raw
            result, data = asyncio.run(trust.run(request,source,extras,progress,timestamp))
        else:
            raise ValueError("Unsupported document operation")
        if data is not None:
            if len(data) > (768<<20):
                raise ValueError("Output limit")
            for i in range(0,len(data),196608):
                send(chunk=base64.b64encode(data[i:i+196608]).decode('ascii'))
        send(result=result, length=0 if data is None else len(data))


while True:
    job = None
    try:
        job = receive()
        dispatch(job)
    except EOFError:
        break
    except Exception as exc:
        # Library errors can include snippets of a document. Do not echo them
        # across the sandbox boundary for inspection requests.
        if isinstance(job, dict) and str(job.get('op', '')).startswith(('inspect','native')):
            from inspector import BodyUnavailable, EditRejected, PlateRejected, ProofRejected
            send(error='BODY_UNAVAILABLE' if isinstance(exc, BodyUnavailable) else
                 'PLATE_REJECTED' if isinstance(exc, PlateRejected) else
                 'PROOF_REJECTED' if isinstance(exc, ProofRejected) else
                 'EDIT_REJECTED' if isinstance(exc, EditRejected) else 'INSPECTION_FAILED')
        else:
            send(error=(type(exc).__name__ + ' · ' + str(exc))[:1400])
    finally:
        job = None

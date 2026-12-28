"""Synthetic decision matrix. This test never opens a signed file or a certificate."""
from trust import profile, NO_NETWORK, CertificateFetchingRule, RevinfoOnlineFetchingRule
assert NO_NETWORK.online_fetching_rule == RevinfoOnlineFetchingRule.LOCAL_ONLY
assert NO_NETWORK.certificate_fetching_rule == CertificateFetchingRule.NEVER_FETCH
sig = dict(decision="PASSED", integrity=True, allowed=True, baseline=True, stampResult="",
           revision=2, oldest='2026-01-01', evidenceCovered=True)
proof = dict(revision=3, dss=dict(ocsps=1,crls=0))
assert profile(sig,[proof],True) == "LTA"
assert profile(sig,[proof],False) == "INDETERMINATE"
assert profile(dict(sig,decision="FAILED"),[proof],True) == "FAILED"
assert profile(dict(sig,allowed=False),[proof],True) == "MODIFIED"
assert profile(dict(sig,stampResult="FAILED"),[proof],True) == "INDETERMINATE"
assert profile(dict(sig,baseline=False),[proof],True) == "CMS"
assert profile(sig,[dict(proof,revision=1)],True) == "NO_ARCHIVE"
assert profile(sig,[dict(proof,dss=dict(ocsps=0,crls=0))],True) == "EVIDENCE_MISSING"
print("Offline policy and 8 synthetic outcomes passed")

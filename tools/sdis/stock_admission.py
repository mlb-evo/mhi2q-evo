"""Offline effects of the confirmed stock authentication handler branches.

This model does not authenticate devices, invoke native callbacks, execute PF
commands or write persistence. Inputs are normalized valid synthetic MACs;
its stricter validation is not a claim about firmware string validation.
"""

from .admission import canonical_mac
from .network import (STOCK_AUTHENTICATED_MAC_CAPACITY, STOCK_SDIS_HOSTNAMES,
                      STOCK_SDIS_ADDRESSES, STOCK_PFCTL_PATH, STOCK_PF_TABLE,
                      STOCK_PERSISTENCE_ARRAY, STOCK_PERSISTENCE_MAC_FIELD,
                      STOCK_DHCP_RESTART_SCRIPT, STOCK_PF_TABLE_FLAG_PREFIX, STOCK_PF_ADD_FLAG)


def authentication_effects(existing, successful_mac):
    macs = [canonical_mac(mac.replace('-', ':')).replace(':', '-') for mac in existing]
    successful_mac = canonical_mac(successful_mac.replace('-', ':')).replace(':', '-')
    if len(macs) > STOCK_AUTHENTICATED_MAC_CAPACITY or len(macs) != len(set(macs)):
        raise ValueError('Existing stock list is outside the two-slot model')
    if successful_mac in macs:
        slot = macs.index(successful_mac)
        return {'branch':'known', 'macs':macs, 'evicted':None,
                'handler_pf_argv':[[STOCK_PFCTL_PATH, STOCK_PF_TABLE_FLAG_PREFIX+STOCK_PF_TABLE, STOCK_PF_ADD_FLAG,
                                    str(STOCK_SDIS_ADDRESSES[slot])]],
                'rewrite_dhcp':False, 'persist_model':False,
                'global_pf_revocation_verified':False}
    macs.append(successful_mac)
    evicted = macs.pop(0) if len(macs) > STOCK_AUTHENTICATED_MAC_CAPACITY else None
    dhcp = ''.join(f'dhcp-host={mac},{STOCK_SDIS_HOSTNAMES[slot]},{STOCK_SDIS_ADDRESSES[slot]}\n'
                   for slot, mac in enumerate(macs))
    return {'branch':'new', 'macs':macs, 'evicted':evicted, 'handler_pf_argv':[],
            'rewrite_dhcp':True, 'dhcp_text':dhcp, 'persist_model':True,
            'persistence_fragment':{STOCK_PERSISTENCE_ARRAY:[{STOCK_PERSISTENCE_MAC_FIELD:mac}
                                                          for mac in macs]},
            'restart_script':STOCK_DHCP_RESTART_SCRIPT,
            'restart_effects_conditional_on_running_dnsmasq':True,
            'global_pf_revocation_verified':False}


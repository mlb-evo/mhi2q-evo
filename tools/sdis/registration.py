"""Bounded offline broker-link model, starting after COMM BROKER_ACK.

Models one ordinary broker proxy and its reverse Agent service. No networking,
timeouts, reconnect, RR stubs or deployment; callers frame returned messages.
"""

from .broker import (AGENT_UUID, BROKER_UUID, BROKER_SERVICE_HANDLE, AgentMethod, BrokerMethod,
                     ServiceAction, ServiceReason, announce_payload,
                     decode_agent_updates, decode_service_updates,
                     service_request_payload)
from .comm import (MessageType, RPC_FIELDS, SINGLE_ID_FIELDS, call_method_message,
                   create_stub_message, decode_call_method, decode_create_stub,
                   proxy_alive_message, stub_created_message)


class BrokerLink:
    def __init__(self, assigned_agent_id, broker_agent_id, broker_proxy_id, agent_stub_id):
        self.agent_id = assigned_agent_id
        self.broker_id = broker_agent_id
        self.proxy_id = broker_proxy_id
        self.agent_stub_id = agent_stub_id
        self.started = False
        self.broker_stub_id = None
        self.callback_created = False
        self.callback_alive = False
        self.services = {}
        self.updates = []

    @property
    def operational(self):
        return self.broker_stub_id is not None and self.callback_alive

    def begin(self):
        if self.started:
            raise ValueError("Broker creation already requested")
        message = create_stub_message(self.agent_id, self.proxy_id, BROKER_UUID, BROKER_SERVICE_HANDLE)
        self.started = True
        return message

    def lookup(self, instance):
        if not self.operational:
            raise ValueError("Broker callback link is not operational")
        return call_method_message(self.broker_stub_id, BrokerMethod.LOOKUP_SERVICE,
                                   service_request_payload(instance, self.agent_id))

    def accept(self, payload):
        if not self.started or not payload:
            raise ValueError("No active broker-link request")
        kind = payload[0]
        if kind == MessageType.STUB_CREATED:
            _, proxy_id, stub_id = RPC_FIELDS.unpack(payload)
            if proxy_id != self.proxy_id or self.broker_stub_id is not None:
                raise ValueError("Unexpected broker stub response")
            self.broker_stub_id = stub_id
            return [proxy_alive_message(stub_id),
                    call_method_message(stub_id, BrokerMethod.ANNOUNCE,
                                        announce_payload(self.agent_id))]
        if kind == MessageType.CREATE_STUB:
            request = decode_create_stub(payload)
            if (self.broker_stub_id is None or self.callback_created or
                    request["agent_id"] != self.broker_id or
                    request["service_uuid"] != AGENT_UUID or
                    request["handle"] != self.agent_id):
                raise ValueError("Unexpected reverse Agent service request")
            self.callback_created = True
            return [stub_created_message(request["proxy_id"], self.agent_stub_id)]
        if kind == MessageType.PROXY_ALIVE:
            _, stub_id = SINGLE_ID_FIELDS.unpack(payload)
            if not self.callback_created or stub_id != self.agent_stub_id:
                raise ValueError("Unexpected Agent proxy-alive notification")
            self.callback_alive = True
            return []
        if kind == MessageType.CALL_METHOD:
            stub_id, method_id, arguments = decode_call_method(payload)
            if not self.operational or stub_id != self.agent_stub_id:
                raise ValueError("Callback targets inactive or unknown Agent stub")
            if method_id == AgentMethod.AGENT_UPDATE:
                self.updates.append((AgentMethod.AGENT_UPDATE, decode_agent_updates(arguments)))
            elif method_id == AgentMethod.SERVICE_UPDATE:
                updates = decode_service_updates(arguments)
                self.updates.append((AgentMethod.SERVICE_UPDATE, updates))
                for event in updates or []:
                    if event is None or event["instance"] is None:
                        continue
                    identity = event["instance"]
                    if (event["action"] == ServiceAction.REGISTERED and
                            event["reason"] == ServiceReason.NORMAL_OPERATION):
                        self.services[identity] = event["home_agent_id"]
                    elif event["action"] in (ServiceAction.UNREGISTERED, ServiceAction.NOT_REGISTERED):
                        self.services.pop(identity, None)
            else:
                raise ValueError("Unsupported Agent callback method")
            return []
        raise ValueError("Message outside supported broker-link model")

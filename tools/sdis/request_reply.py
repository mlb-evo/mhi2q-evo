"""One offline request/reply link on an already selected service connection.

The broker must resolve service/home agent and check its interface key first.
This model does not establish that connection, register local services, allocate
IDs, handle failures/disconnects, or implement the firmware dispatcher.
"""

from .comm import (INVALID_OBJECT_ID, MessageType, call_method_message, create_rrstub_message,
                   decode_call_method, decode_rrstub_created, proxy_alive_message)


class RequestReplyLink:
    def __init__(self, agent_id, proxy_id, reply_stub_id, instance, reply_instance):
        if not all(0 <= value < INVALID_OBJECT_ID for value in (proxy_id, reply_stub_id)):
            raise ValueError("Invalid local proxy/reply stub ID")
        self.agent_id = agent_id
        self.proxy_id = proxy_id
        self.reply_stub_id = reply_stub_id
        self.instance = instance
        self.reply_instance = reply_instance
        self.started = False
        self.request_stub_id = None
        self.reply_proxy_id = None
        self.replies = []

    @property
    def operational(self):
        return self.request_stub_id is not None

    def begin(self):
        if self.started:
            raise ValueError("RR creation already requested")
        message = create_rrstub_message(
            self.agent_id, self.proxy_id, self.reply_stub_id,
            self.instance.uuid, self.instance.handle,
            self.reply_instance.uuid, self.reply_instance.handle)
        self.started = True
        return message

    def call(self, method_id, arguments):
        if not self.operational:
            raise ValueError("RR request/reply pair is not operational")
        return call_method_message(self.request_stub_id, method_id, arguments)

    def accept(self, payload):
        if not self.started or not payload:
            raise ValueError("No active RR request")
        if payload[0] == MessageType.RRSTUB_CREATED:
            response = decode_rrstub_created(payload)
            if (response["proxy_id"] != self.proxy_id or self.operational or
                    response["request_stub_id"] == INVALID_OBJECT_ID or
                    response["reply_proxy_id"] == INVALID_OBJECT_ID):
                raise ValueError("Unexpected RR response")
            self.request_stub_id = response["request_stub_id"]
            self.reply_proxy_id = response["reply_proxy_id"]
            # Local reply stub goes live with request proxy; no extra reply
            # PROXY_ALIVE is awaited. The server reply proxy has replyProxyFlag.
            return [proxy_alive_message(self.request_stub_id)]
        if payload[0] == MessageType.CALL_METHOD:
            stub, method, arguments = decode_call_method(payload)
            if not self.operational or stub != self.reply_stub_id:
                raise ValueError("Reply targets inactive or unknown stub")
            self.replies.append((method, arguments))
            return []
        raise ValueError("Message outside supported RR link model")

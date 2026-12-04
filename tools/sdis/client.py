"""Experimental COMM v5 client. Endpoints are explicit; no discovery/deployment.

Run only manually. Tests use a local mutually authenticated TLS simulator.
"""

import argparse
import asyncio
from dataclasses import dataclass
import json
import math
from pathlib import Path
import sys

from . import audio, hmisync, master_control
from .broker import (BROKER_UUID, BROKER_INTERFACE_KEY, BROKER_SERVICE_HANDLE, AgentMethod, BrokerMethod,
                     InstanceID, ServiceAction, ServiceReason, service_request_payload)
from .comm import (INVALID_OBJECT_ID, MessageType, SINGLE_ID_FIELDS, MESSAGE_TYPE_BYTES,
                   call_method_message, decode_announce, decode_broker_ack,
                   decode_call_method, decode_rrstub_created, decode_stub_failed,
                   destroy_stub_message, init_message, set_feature_message,
                   static_init_message, reply_service_handle, AGENT_ID_VALUE_MASK)
from .dispatch import decode_notification
from .registration import BrokerLink
from .request_reply import RequestReplyLink
from .transport import Endpoint, open_tls, tls_context, validate_server_pin


REQUEST_TIMEOUT_SECONDS = 10.0
RECONNECT_DELAY_SECONDS = 2.0
MAX_QUEUED_EVENTS = 256
FIRST_LOCAL_OBJECT_ID = 1
FIRST_REPLY_HANDLE = 1
INITIAL_AGENT_EPOCH = 0
DEFAULT_PROPOSAL_ID = 1


class SessionLost(ConnectionError):
    pass


@dataclass(frozen=True)
class Service:
    uuid: str
    key: str
    reply_uuid: str
    reply_key: str
    subscription: object


SERVICES = {
    "instance": Service(hmisync.INSTANCE_UUID, hmisync.INSTANCE_INTERFACE_KEY,
                        hmisync.INSTANCE_REPLY_UUID, hmisync.INSTANCE_REPLY_INTERFACE_KEY, None),
    "master_control": Service(master_control.MASTER_CONTROL_UUID,
                              master_control.MASTER_CONTROL_INTERFACE_KEY,
                              master_control.MASTER_CONTROL_REPLY_UUID,
                              master_control.MASTER_CONTROL_REPLY_INTERFACE_KEY,
                              master_control.master_control_notification_message),
    "audio": Service(audio.AUDIO_UUID, audio.AUDIO_INTERFACE_KEY,
                     audio.AUDIO_REPLY_UUID, audio.AUDIO_REPLY_INTERFACE_KEY,
                     audio.audio_notification_message),
    "media": Service(hmisync.MEDIA_UUID, hmisync.MEDIA_INTERFACE_KEY,
                     hmisync.MEDIA_REPLY_UUID, hmisync.MEDIA_REPLY_INTERFACE_KEY,
                     hmisync.media_notification_message),
}


@dataclass
class ControlLatch:
    attempted: bool = False


class Session:
    def __init__(self, config, context, emit, connector=open_tls):
        self.config = config
        self.context = context
        self.emit = emit
        self.connector = connector
        self.queue = asyncio.Queue(MAX_QUEUED_EVENTS)
        self.channels = {}
        self.tasks = []
        self.epochs = {}
        self.links = {}
        self.proxy_links = {}
        self.reply_links = {}
        self.reply_services = []
        self.lookup_results = {}
        self.used_services = {}
        self.state = {}
        self.instance_response = None
        self.broker = None
        self.closing = False
        self.next_object = FIRST_LOCAL_OBJECT_ID
        self.next_handle = FIRST_REPLY_HANDLE

    def allocate_object(self):
        value = self.next_object
        if value >= INVALID_OBJECT_ID:
            raise ValueError("Local object ID pool exhausted")
        self.next_object += 1
        return value

    async def handshake(self, io, peer, broker=False):
        message = (init_message(self.config.get("proposal_id", DEFAULT_PROPOSAL_ID),
                                INITIAL_AGENT_EPOCH) if broker else
                   static_init_message(self.agent_id, self.agent_epoch))
        await io.send(message)
        announce = decode_announce(await asyncio.wait_for(io.recv(), REQUEST_TIMEOUT_SECONDS))
        if announce["agent_id"] != peer:
            raise ValueError("ANNOUNCE peer does not match configured route")
        if peer in self.epochs and self.epochs[peer] != announce["epoch"]:
            raise SessionLost(f"Agent {peer} epoch changed during handshake")
        self.epochs[peer] = announce["epoch"]
        await io.send(set_feature_message(announce["feature"]))
        if broker:
            ack = decode_broker_ack(await asyncio.wait_for(io.recv(), REQUEST_TIMEOUT_SECONDS))
            if (ack["broker_id"] != peer or ack["service_uuid"] != BROKER_UUID or
                    ack["interface_key"] != BROKER_INTERFACE_KEY or ack["handle"] != BROKER_SERVICE_HANDLE):
                raise ValueError("Unexpected broker identity/interface key")
            self.agent_id = ack["assigned_id"]
            self.agent_epoch = ack["assigned_epoch"]
            self.epochs[self.agent_id] = self.agent_epoch

    async def receive_loop(self, peer, io):
        try:
            while True:
                await self.queue.put((peer, await io.recv(), None))
        except asyncio.CancelledError:
            raise
        except Exception as error:
            await self.queue.put((peer, None, error))

    async def channel(self, peer, is_broker=False):
        if peer in self.channels:
            return self.channels[peer]
        route = self.config["broker"] if is_broker else self.config["routes"].get(str(peer))
        if route is None:
            raise ValueError(f"No explicit route for home agent {peer}")
        endpoint = Endpoint(route["host"], route["port"], route["server_name"])
        io = await self.connector(endpoint, self.context)
        self.channels[peer] = io
        await self.handshake(io, peer, is_broker)
        self.tasks.append(asyncio.create_task(self.receive_loop(peer, io)))
        return io

    async def until(self, predicate, timeout=REQUEST_TIMEOUT_SECONDS):
        deadline = asyncio.get_running_loop().time() + timeout
        while not predicate():
            remaining = deadline - asyncio.get_running_loop().time()
            if remaining <= 0:
                raise TimeoutError("COMM operation timed out")
            peer, payload, error = await asyncio.wait_for(self.queue.get(), remaining)
            if error:
                raise SessionLost(f"Agent {peer} connection lost") from error
            await self.dispatch(peer, payload)

    async def dispatch(self, peer, payload):
        kind = payload[0]
        if kind == MessageType.PING:
            if len(payload) != MESSAGE_TYPE_BYTES:
                raise ValueError("Malformed PING")
            return  # Stock handlePing is a no-op, not an echo.
        if kind in (MessageType.EXIT, MessageType.DROP, MessageType.REJECT):
            raise SessionLost(f"Agent {peer} terminated connection, type {kind}")
        if kind == MessageType.STUB_FAILED:
            failure = decode_stub_failed(payload)
            raise SessionLost(f"Stub creation failed on agent {peer}: {failure}")
        if kind == MessageType.DESTROY_STUB:
            if len(payload) != SINGLE_ID_FIELDS.size:
                raise ValueError("Malformed DESTROY_STUB")
            raise SessionLost(f"Agent {peer} destroyed a local stub")
        if peer == self.broker_id and kind in (MessageType.CREATE_STUB, MessageType.STUB_CREATED,
                                               MessageType.PROXY_ALIVE):
            for message in self.broker.accept(payload):
                await self.channels[peer].send(message)
            return
        if kind == MessageType.RRSTUB_CREATED:
            response = decode_rrstub_created(payload)
            role = self.proxy_links.get((peer, response["proxy_id"]))
            if role is None:
                raise ValueError("RR response has no pending proxy")
            link = self.links[role][1]
            for message in link.accept(payload):
                await self.channels[peer].send(message)
            return
        if kind != MessageType.CALL_METHOD:
            raise ValueError(f"Unsupported lifecycle message {kind}")
        stub, method, arguments = decode_call_method(payload)
        if peer == self.broker_id and stub == self.broker.agent_stub_id:
            self.broker.accept(payload)
            callback, updates = self.broker.updates.pop()
            if callback == AgentMethod.AGENT_UPDATE:
                for update in updates or []:
                    if update is None:
                        continue
                    target, epoch = update["agent_id"], update["agent_epoch"]
                    if target in self.epochs and epoch != self.epochs[target]:
                        raise SessionLost(f"Agent {target} epoch changed")
                    self.epochs[target] = epoch
            else:
                for update in updates or []:
                    if update is None or update["instance"] is None:
                        continue
                    instance = update["instance"]
                    self.lookup_results[instance] = update
                    if (instance in self.used_services and
                            (update["action"] != ServiceAction.REGISTERED or
                             update["reason"] != ServiceReason.NORMAL_OPERATION or
                             update["home_agent_id"] != self.used_services[instance])):
                        raise SessionLost("Previously resolved service became unavailable")
            return
        role = self.reply_links.get((peer, stub))
        if role is None:
            raise ValueError("CALL_METHOD targets unknown local stub")
        link = self.links[role][1]
        link.accept(payload)
        link.replies.clear()
        value = decode_notification(role, method, arguments)
        if value.get("factory_reset_notification"):
            raise SessionLost("HU sent a factory-reset notification")
        self.state[(role, method)] = value
        if role == "instance" and method == hmisync.InstanceReplyMethod.RESPONSE_INSTANCE_ID:
            if (value["asi_id"] != hmisync.MEDIA_UUID or
                    value["device_id"] != self.config["device_id"]):
                raise ValueError("Instance response does not match outstanding request")
            self.instance_response = value
        # Do not print serial in the matched response.
        visible = dict(value)
        if "device_id" in visible:
            visible["device_id"] = "matched"
        self.emit({"event": "callback", "role": role, "method_id": method, "value": visible})

    async def broker_service_request(self, method, instance):
        self.lookup_results.pop(instance, None)
        await self.channels[self.broker_id].send(call_method_message(
            self.broker.broker_stub_id, method,
            service_request_payload(instance, self.agent_id)))
        await self.until(lambda: instance in self.lookup_results)
        event = self.lookup_results[instance]
        expected = (ServiceAction.UNREGISTERED if method == BrokerMethod.UNREGISTER_SERVICE
                    else ServiceAction.REGISTERED)
        if event["action"] != expected or event["reason"] != ServiceReason.NORMAL_OPERATION:
            raise SessionLost(f"Broker service result: action={event['action']} reason={event['reason']}")
        return event["home_agent_id"]

    async def open_service(self, role, handle):
        service = SERVICES[role]
        instance = InstanceID(service.uuid, handle, service.key)
        peer = await self.broker_service_request(BrokerMethod.LOOKUP_SERVICE, instance)
        self.used_services[instance] = peer
        io = await self.channel(peer)
        reply = InstanceID(service.reply_uuid, reply_service_handle(self.agent_id, self.next_handle),
                           service.reply_key)
        self.next_handle += 1
        # Stock AgentWorker registers the local reply service before connecting RR.
        self.reply_services.append(reply)
        registered_home = await self.broker_service_request(BrokerMethod.REGISTER_SERVICE, reply)
        if registered_home != self.agent_id:
            raise SessionLost("Reply service registered on unexpected home agent")
        proxy, stub = self.allocate_object(), self.allocate_object()
        link = RequestReplyLink(self.agent_id, proxy, stub, instance, reply)
        self.links[role] = (peer, link)
        self.proxy_links[(peer, proxy)] = role
        self.reply_links[(peer, stub)] = role
        await io.send(link.begin())
        await self.until(lambda: link.operational)
        if service.subscription:
            await io.send(service.subscription(link.request_stub_id))

    async def start(self):
        self.broker_id = self.config["broker"]["agent_id"]
        io = await self.channel(self.broker_id, True)
        self.broker = BrokerLink(self.agent_id, self.broker_id,
                                 self.allocate_object(), self.allocate_object())
        await io.send(self.broker.begin())
        await self.until(lambda: self.broker.operational)
        await self.open_service("instance", hmisync.DEFAULT_INSTANCE_SERVICE_HANDLE)
        peer, link = self.links["instance"]
        await self.channels[peer].send(hmisync.request_instance_message(
            link.request_stub_id, hmisync.MEDIA_UUID, self.config["device_id"]))
        await self.until(lambda: self.instance_response is not None)
        if (self.instance_response["result_code"] != hmisync.InstanceResult.SUCCESS or
                self.instance_response["instance_id"] < 0):
            raise ValueError("HU did not allocate a media instance")
        await self.open_service("master_control", master_control.DEFAULT_MASTER_CONTROL_HANDLE)
        await self.open_service("audio", audio.DEFAULT_AUDIO_HANDLE)
        await self.open_service("media", self.instance_response["instance_id"])
        self.emit({"event": "ready", "agent_id": self.agent_id, "agent_epoch": self.agent_epoch})

    async def pause_once(self, latch):
        if latch.attempted:
            return
        required = (("master_control", master_control.MasterControlReplyMethod.UPDATE_LOCK_STATE),
                    ("master_control", master_control.MasterControlReplyMethod.UPDATE_BLOCK_STATE),
                    ("media", hmisync.MediaReplyMethod.UPDATE_PLAYBACK_POSSIBLE))
        await self.until(lambda: all(key in self.state for key in required))
        lock, block, possible = (self.state[key] for key in required)
        blocked = master_control.BlockState.BLOCKED | master_control.BlockState.BLOCK_ENTERTAINMENT_SOURCES
        if (not all(item["is_valid"] for item in (lock, block, possible)) or
                lock["lock_state"] != master_control.LockState.UNLOCKED or
                block["block_state"] & blocked or
                possible["possible"] != hmisync.PlaybackPossible.OK):
            raise RuntimeError("Pause withheld: invalid or restrictive observed state")
        peer, link = self.links["media"]
        latch.attempted = True  # Before send: uncertain transmission must not be replayed.
        await self.channels[peer].send(hmisync.pause_message(link.request_stub_id))
        self.emit({"event": "pause_sent", "success_acknowledged": False})

    async def observe(self, seconds):
        deadline = asyncio.get_running_loop().time() + seconds
        while asyncio.get_running_loop().time() < deadline:
            try:
                await self.until(lambda: False, deadline - asyncio.get_running_loop().time())
            except TimeoutError:
                return

    async def close(self, graceful=False):
        self.closing = True
        if graceful and self.broker and self.broker.operational:
            try:
                for peer, link in self.links.values():
                    if link.operational:
                        await self.channels[peer].send(destroy_stub_message(link.request_stub_id))
                for instance in reversed(self.reply_services):
                    await self.broker_service_request(BrokerMethod.UNREGISTER_SERVICE, instance)
            except (OSError, ValueError, TimeoutError):
                pass  # Connection loss falls back to broker disconnect cleanup.
        for task in self.tasks:
            task.cancel()
        await asyncio.gather(*self.tasks, return_exceptions=True)
        await asyncio.gather(*(io.close() for io in self.channels.values()), return_exceptions=True)
        self.reply_links.clear()
        self.links.clear()
        self.reply_services.clear()
        self.state.clear()


async def run_client(config, context, emit, duration, retries, pause=False, connector=open_tls):
    latch = ControlLatch()
    for attempt in range(retries + 1):
        session = Session(config, context, emit, connector)
        success = False
        try:
            await session.start()
            if pause:
                await session.pause_once(latch)
            await session.observe(duration)
            success = True
            return
        except (OSError, ValueError, TimeoutError) as error:
            emit({"event": "session_lost", "attempt": attempt,
                  "error": str(error), "pause_attempted": latch.attempted})
            if attempt == retries:
                raise
        finally:
            await session.close(success)
        await asyncio.sleep(RECONNECT_DELAY_SECONDS)


def load_config(path):
    path = Path(path).resolve()
    config = json.loads(path.read_text())
    try:
        if not isinstance(config["device_id"], str) or not config["device_id"]:
            raise ValueError("Config requires a stable string device_id")
        hmisync.optional_string(config["device_id"])
        if not isinstance(config["routes"], dict):
            raise ValueError("Routes must map agent IDs to explicit endpoints")
        peers = [config["broker"]["agent_id"], *map(int, config["routes"])]
        peers.append(config.get("proposal_id", DEFAULT_PROPOSAL_ID))
        if not all(isinstance(peer, int) and 0 <= peer <= AGENT_ID_VALUE_MASK for peer in peers):
            raise ValueError("Agent IDs must fit the static agent namespace")
        for route in [config["broker"], *config["routes"].values()]:
            Endpoint(route["host"], route["port"], route["server_name"])
        for name in ("ca_file", "cert_file", "key_file"):
            value = Path(config["tls"][name])
            config["tls"][name] = str(value if value.is_absolute() else path.parent / value)
        if set(config["tls"]) - {"ca_file", "cert_file", "key_file", "legacy_tls", "legacy_x509", "server_cert_sha256"}:
            raise ValueError("Unknown TLS configuration field")
        for flag in ("legacy_tls", "legacy_x509"):
            if not isinstance(config["tls"].get(flag, False), bool):
                raise ValueError(f"{flag} must be a boolean")
        validate_server_pin(config["tls"].get("server_cert_sha256"),
                            config["tls"].get("legacy_x509", False))
    except (KeyError, TypeError) as error:
        raise ValueError("Missing or malformed SDIS configuration field") from error
    return config


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=("plan", "observe"))
    parser.add_argument("--config", required=True)
    parser.add_argument("--duration", type=float, default=60.0)
    parser.add_argument("--retries", type=int, default=2)
    parser.add_argument("--pause-once", action="store_true")
    args = parser.parse_args()
    if not math.isfinite(args.duration) or args.duration <= 0 or args.retries < 0:
        parser.error("Duration must be positive and retries nonnegative")
    try:
        config = load_config(args.config)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    emit = lambda event: print(json.dumps(event, ensure_ascii=False), flush=True)
    if args.mode == "plan":
        emit({"event": "plan", "broker": config["broker"], "routes": config["routes"],
              "services": list(SERVICES), "tls_verification": "CA and hostname required",
              "server_cert_sha256": config["tls"].get("server_cert_sha256"),
              "legacy_x509": config["tls"].get("legacy_x509", False),
              "pause_once": args.pause_once, "connects": False})
        return
    try:
        context = tls_context(**config["tls"])
        asyncio.run(run_client(config, context, emit, args.duration, args.retries, args.pause_once))
    except KeyboardInterrupt:
        pass
    except (OSError, ValueError, RuntimeError) as error:
        print(f"SDIS client stopped: {error}", file=sys.stderr)
        raise SystemExit(1)


if __name__ == "__main__":
    main()

import de.esolutions.fw.comm.core.ServiceInstanceID;
import de.esolutions.fw.comm.core.message.AbstractMessage;
import de.esolutions.fw.comm.core.message.AnnounceFeatureMessageV4;
import de.esolutions.fw.comm.core.message.BrokerAckMessageV4;
import de.esolutions.fw.comm.core.message.CallMethodMessage;
import de.esolutions.fw.comm.core.message.CreateStubMessage;
import de.esolutions.fw.comm.core.message.InitMessageV4;
import de.esolutions.fw.comm.core.message.DestroyStubMessage;
import de.esolutions.fw.comm.core.message.StubFailedMessage;
import de.esolutions.fw.comm.core.message.SetFeatureMessage;
import de.esolutions.fw.comm.core.message.StubCreatedMessage;
import de.esolutions.fw.comm.core.message.ProxyAliveMessage;
import de.esolutions.fw.comm.core.message.CreateRRStubMessage;
import de.esolutions.fw.comm.core.message.RRStubCreatedMessage;
import de.esolutions.fw.comm.agent.broker.v4.BrokerIDLTool;
import de.esolutions.fw.comm.comm.broker.v4.InstanceID;
import de.esolutions.fw.comm.comm.broker.v4.UpdateEvent;
import de.esolutions.fw.comm.comm.broker.v4.impl.UpdateEventSerializer;
import de.esolutions.fw.util.serializer.ISerializer;
import de.esolutions.fw.util.serializer.ISerializable;
import de.esolutions.fw.util.serializer.exception.SerializerException;
import de.esolutions.fw.util.serializer.adapter.DefaultExtendedSerializer;
import de.esolutions.fw.util.serializer.adapter.GenericSerializable;
import de.esolutions.fw.util.serializer.stream.BEDefaultSerializer;
import de.esolutions.fw.util.transport.buffer.TransportBuffer;
import de.esolutions.fw.util.transport.packet.PacketHeader;

/** Execute only saved firmware serializers, without agents or connections. */
public final class SdisCommFirmwareOracle {
    private static ISerializable audioContextReplyPayload(String suffix,
            de.esolutions.fw.comm.asi.hmisync.audio.AudioState state, boolean valid)
            throws Exception {
        Class owner = Class.forName(
              "de.esolutions.fw.comm.asi.hmisync.audio.impl.ASIHMISyncAudioReplyProxy");
        Class type = Class.forName(owner.getName() + "$" + suffix);
        java.lang.reflect.Constructor ctor = type.getDeclaredConstructor(new Class[] {
              owner, de.esolutions.fw.comm.asi.hmisync.audio.AudioState.class, Boolean.TYPE});
        ctor.setAccessible(true);
        return (ISerializable) ctor.newInstance(new Object[] {null, state, Boolean.valueOf(valid)});
    }
    private static ISerializable masterControlReplyPayload(String suffix, int value, boolean valid)
            throws Exception {
        Class owner = Class.forName(
              "de.esolutions.fw.comm.asi.hmisync.mastercontrol.impl.ASIHMISyncMasterControlReplyProxy");
        Class type = Class.forName(owner.getName() + "$" + suffix);
        java.lang.reflect.Constructor ctor = type.getDeclaredConstructor(
              new Class[] {owner, Integer.TYPE, Boolean.TYPE});
        ctor.setAccessible(true);
        return (ISerializable) ctor.newInstance(new Object[] {
              null, new Integer(value), Boolean.valueOf(valid)});
    }
    private static ISerializable mediaReplyPayload(String suffix, int value, Boolean valid)
            throws Exception {
        Class owner = Class.forName(
              "de.esolutions.fw.comm.asi.hmisync.media.impl.ASIHMISyncMediaReplyProxy");
        Class type = Class.forName(owner.getName() + "$" + suffix);
        java.lang.reflect.Constructor ctor;
        Object[] args;
        if (valid == null) {
            ctor = type.getDeclaredConstructor(new Class[] {owner, Integer.TYPE});
            args = new Object[] {null, new Integer(value)};
        } else {
            ctor = type.getDeclaredConstructor(new Class[] {owner, Integer.TYPE, Boolean.TYPE});
            args = new Object[] {null, new Integer(value), valid};
        }
        ctor.setAccessible(true);
        return (ISerializable) ctor.newInstance(args);
    }
    private static ISerializable brokerPayload(String suffix, InstanceID id, Integer agent)
            throws Exception {
        Class owner = Class.forName("de.esolutions.fw.comm.comm.broker.v4.impl.BrokerProxy");
        Class type = Class.forName(owner.getName() + "$" + suffix);
        java.lang.reflect.Constructor ctor;
        Object[] args;
        if (agent == null) {
            ctor = type.getDeclaredConstructor(new Class[] {owner, InstanceID.class});
            args = new Object[] {null, id};
        } else {
            ctor = type.getDeclaredConstructor(new Class[] {owner, InstanceID.class, Integer.TYPE});
            args = new Object[] {null, id, agent};
        }
        ctor.setAccessible(true);
        return (ISerializable) ctor.newInstance(args);
    }
    private static void check(String label, AbstractMessage message, String expected)
            throws Exception {
        int size = message.size();
        TransportBuffer buffer = new TransportBuffer(size);
        message.write(buffer);
        byte[] header = PacketHeader.encode(size);
        StringBuffer actual = new StringBuffer();
        byte[][] parts = new byte[][] {header, buffer.data()};
        for (int p = 0; p < parts.length; p++) {
            for (int i = 0; i < parts[p].length; i++) {
                int value = parts[p][i] & 255;
                actual.append(Character.forDigit(value >>> 4, 16));
                actual.append(Character.forDigit(value & 15, 16));
            }
        }
        if (!expected.equals(actual.toString())) {
            throw new Exception(label + " expected=" + expected + " actual=" + actual);
        }
        System.out.println(label + " OK " + actual);
    }

    public static void main(String[] args) throws Exception {
        ISerializer serializer = new DefaultExtendedSerializer(new BEDefaultSerializer());
        check("INIT", new InitMessageV4(serializer, (short) 0x8123, (byte) 5, (short) 0x456),
              "00000006000581230456");
        check("STATIC_INIT", new InitMessageV4(serializer, (short) 0x123, (byte) 5, (short) 7),
              "00000006000501230007");
        check("DESTROY_STUB", new DestroyStubMessage(serializer, (short) 9), "00000003050009");
        check("STUB_FAILED", new StubFailedMessage(serializer, (short) 7, (byte) 4), "000000040b000704");
        check("ANNOUNCE_FEATURE", new AnnounceFeatureMessageV4(serializer,
              (short) 100, (byte) 0xa5, (short) 7), "00000006010064a50007");
        check("SET_FEATURE", new SetFeatureMessage(serializer, (byte) 0xa5), "0000000202a5");
        ServiceInstanceID instance = new ServiceInstanceID(
              "00112233-4455-6677-8899-aabbccddeeff", 0x01020304,
              "ffeeddcc-bbaa-9988-7766-554433221100");
        check("BROKER_ACK", new BrokerAckMessageV4(serializer, (short) 100,
              instance, (short) 0x123, (short) 0x456),
              "0000002b09006400112233445566778899aabbccddeeff01020304" +
              "ffeeddccbbaa9988776655443322110001230456");
        check("CREATE_STUB", new CreateStubMessage(serializer, (short) 0x123,
              (short) 7, instance), "00000019030123000700112233445566778899aabbccddeeff01020304");
        check("CALL_METHOD", new CallMethodMessage(serializer, (short) 9, (short) 3, null),
              "000000050600090003");
        check("STUB_CREATED", new StubCreatedMessage(serializer, (short) 7, (short) 9),
              "000000050400070009");
        check("PROXY_ALIVE", new ProxyAliveMessage(serializer, (short) 9), "00000003070009");
        final InstanceID idl = BrokerIDLTool.convertInstanceIDToIDL(instance);
        String encodedInstance = "0000000000001000112233445566778899aabbccddeeff01020304" +
              "000000000010ffeeddccbbaa99887766554433221100";
        check("BROKER_ANNOUNCE", new CallMethodMessage(serializer, (short) 9, (short) 0,
              brokerPayload("1", idl, null)), "000000360600090000" + encodedInstance);
        check("BROKER_LOOKUP", new CallMethodMessage(serializer, (short) 9, (short) 1,
              brokerPayload("4", idl, new Integer(0x123))),
              "000000380600090001" + encodedInstance + "0123");
        check("BROKER_REGISTER", new CallMethodMessage(serializer, (short) 9, (short) 2,
              brokerPayload("2", idl, new Integer(0x123))),
              "000000380600090002" + encodedInstance + "0123");
        check("BROKER_NULL_LOOKUP", new CallMethodMessage(serializer, (short) 9, (short) 1,
              brokerPayload("4", null, new Integer(0x123))), "000000080600090001ff0123");
        final UpdateEvent event = new UpdateEvent();
        event.action = 0;
        event.reason = 0;
        event.svc_id = idl;
        event.home_agent_id = 200;
        check("SERVICE_UPDATE", new CallMethodMessage(serializer, (short) 11, (short) 2,
              new ISerializable() {
                  public void serialize(ISerializer output) throws SerializerException {
                      UpdateEventSerializer.putOptionalUpdateEventVarArray(output,
                          new UpdateEvent[] {event});
                  }
              }), "0000004606000b0002" + "0000000001000000000000000000" +
              encodedInstance + "00c8");
        check("MEDIA_PAUSE", new CallMethodMessage(serializer, (short) 12, (short) 6, null),
              "0000000506000c0006");
        GenericSerializable request = new GenericSerializable();
        request.putOptionalString("media");
        request.putOptionalString("DEV123");
        check("INSTANCE_REQUEST", new CallMethodMessage(serializer, (short) 12, (short) 3,
              request), "0000001806000c0003000000056d6564696100000006444556313233");
        GenericSerializable nullableRequest = new GenericSerializable();
        nullableRequest.putOptionalString(null);
        nullableRequest.putOptionalString("\u00e9");
        check("INSTANCE_NULL_UTF8_REQUEST", new CallMethodMessage(serializer,
              (short) 12, (short) 3, nullableRequest), "0000000c06000c0003ff00000002c3a9");
        Class replyOwner = Class.forName(
              "de.esolutions.fw.comm.asi.hmisync.instance.impl.ASIHMISyncInstanceReplyProxy");
        Class replyType = Class.forName(replyOwner.getName() + "$1");
        java.lang.reflect.Constructor replyCtor = replyType.getDeclaredConstructor(
              new Class[] {replyOwner, String.class, String.class, Integer.TYPE, Integer.TYPE});
        replyCtor.setAccessible(true);
        ISerializable reply = (ISerializable) replyCtor.newInstance(
              new Object[] {null, "media", "DEV123", new Integer(0x01020304), new Integer(-1)});
        check("INSTANCE_RESPONSE", new CallMethodMessage(serializer, (short) 13, (short) 4,
              reply), "0000002006000d0004000000056d65646961" +
              "0000000644455631323301020304ffffffff");
        ServiceInstanceID replyInstance = new ServiceInstanceID(
              "ffeeddcc-bbaa-9988-7766-554433221100", 0x05060708,
              "00112233-4455-6677-8899-aabbccddeeff");
        check("CREATE_RRSTUB", new CreateRRStubMessage(serializer, (short) 0x123,
              (short) 7, (short) 11, instance, replyInstance),
              "0000002f0c0123000700112233445566778899aabbccddeeff01020304" +
              "ffeeddccbbaa9988776655443322110005060708000b");
        check("RRSTUB_CREATED", new RRStubCreatedMessage(serializer, (short) 7,
              (short) 9, (short) 8), "000000070d000700090008");
        check("MEDIA_SET_NOTIFICATION", new CallMethodMessage(serializer,
              (short) 12, (short) 14, null), "0000000506000c000e");
        check("MEDIA_PLAYBACK_STATE", new CallMethodMessage(serializer,
              (short) 11, (short) 27, mediaReplyPayload("10", 1, Boolean.TRUE)),
              "0000000a06000b001b00000001ff");
        check("MEDIA_PLAYBACK_POSSIBLE", new CallMethodMessage(serializer,
              (short) 11, (short) 37, mediaReplyPayload("20", -1, Boolean.FALSE)),
              "0000000a06000b0025ffffffff00");
        check("MEDIA_CMD_BLOCKED", new CallMethodMessage(serializer,
              (short) 11, (short) 35, mediaReplyPayload("1", 1, null)),
              "0000000906000b002300000001");
        check("MASTER_CONTROL_NOTIFICATION", new CallMethodMessage(serializer,
              (short) 12, (short) 5, null), "0000000506000c0005");
        check("MASTER_CONTROL_LOCK", new CallMethodMessage(serializer,
              (short) 11, (short) 11, masterControlReplyPayload("8", 2, true)),
              "0000000a06000b000b00000002ff");
        check("MASTER_CONTROL_BLOCK", new CallMethodMessage(serializer,
              (short) 11, (short) 9, masterControlReplyPayload("9", 6, false)),
              "0000000a06000b00090000000600");
        check("AUDIO_NOTIFICATION", new CallMethodMessage(serializer,
              (short) 12, (short) 9, null), "0000000506000c0009");
        check("AUDIO_CONTEXT", new CallMethodMessage(serializer, (short) 11, (short) 14,
              audioContextReplyPayload("5",
              new de.esolutions.fw.comm.asi.hmisync.audio.AudioState(3, 1), true)),
              "0000000f06000b000e000000000300000001ff");
        check("FRONT_AUDIO_CONTEXT", new CallMethodMessage(serializer, (short) 11, (short) 15,
              audioContextReplyPayload("6",
              new de.esolutions.fw.comm.asi.hmisync.audio.AudioState(2, 0), false)),
              "0000000f06000b000f00000000020000000000");
        check("NULL_AUDIO_CONTEXT", new CallMethodMessage(serializer, (short) 11, (short) 14,
              audioContextReplyPayload("5", null, true)), "0000000706000b000effff");
        Class audioOwner = Class.forName(
              "de.esolutions.fw.comm.asi.hmisync.audio.impl.ASIHMISyncAudioReplyProxy");
        Class audibleType = Class.forName(audioOwner.getName() + "$11");
        java.lang.reflect.Constructor audibleCtor = audibleType.getDeclaredConstructor(
              new Class[] {audioOwner, Integer.TYPE, Boolean.TYPE});
        audibleCtor.setAccessible(true);
        ISerializable audible = (ISerializable) audibleCtor.newInstance(
              new Object[] {null, new Integer(32), Boolean.TRUE});
        check("AUDIO_AUDIBLE_STATE", new CallMethodMessage(serializer,
              (short) 11, (short) 24, audible), "0000000a06000b001800000020ff");
    }
}

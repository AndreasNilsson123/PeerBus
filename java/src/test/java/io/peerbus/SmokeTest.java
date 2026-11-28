package io.peerbus;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertNotNull;

import com.google.protobuf.InvalidProtocolBufferException;
import io.peerbus.v1.Envelope;
import io.peerbus.v1.Kind;
import org.junit.jupiter.api.Test;
import org.zeromq.SocketType;
import org.zeromq.ZContext;
import org.zeromq.ZMQ;

/** Checks that code generation and the dependencies work together. */
class SmokeTest {

    @Test
    void envelopeCrossesAZeroMqSocket() throws InvalidProtocolBufferException {
        Envelope sent = Envelope.newBuilder()
                .setProtocolVersion(Protocol.VERSION)
                .setKind(Kind.KIND_REQUEST)
                .setSubject("quote.get")
                .build();

        try (ZContext context = new ZContext()) {
            ZMQ.Socket receiver = context.createSocket(SocketType.PAIR);
            ZMQ.Socket sender = context.createSocket(SocketType.PAIR);
            receiver.setReceiveTimeOut(5_000);
            receiver.bind("inproc://smoke");
            sender.connect("inproc://smoke");

            sender.send(sent.toByteArray());
            byte[] frame = receiver.recv();

            assertNotNull(frame);
            assertEquals(sent, Envelope.parseFrom(frame));
        }
    }
}

import com.google.protobuf.gradle.proto

plugins {
    `java-library`
    id("com.google.protobuf") version "0.10.1"
}

group = "io.peerbus"
version = "0.0.0"

repositories {
    mavenCentral()
}

// The Protobuf compiler and runtime versions must match.
val protobufVersion = "4.36.2"

dependencies {
    api("org.zeromq:jeromq:0.6.0")
    api("com.google.protobuf:protobuf-java:$protobufVersion")

    testImplementation(platform("org.junit:junit-bom:6.1.3"))
    testImplementation("org.junit.jupiter:junit-jupiter")
    testRuntimeOnly("org.junit.platform:junit-platform-launcher")
}

protobuf {
    protoc {
        artifact = "com.google.protobuf:protoc:$protobufVersion"
    }
}

// The .proto files are shared with the other languages.
sourceSets {
    main {
        proto {
            srcDir("../proto")
        }
    }
}

tasks.withType<JavaCompile>().configureEach {
    options.release = 17
    options.encoding = "UTF-8"
}

tasks.test {
    useJUnitPlatform()
}

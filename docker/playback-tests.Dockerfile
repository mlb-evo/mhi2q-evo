# Compose already builds the local C/Python host-test image. No package install.
FROM eclipse-temurin:8-jdk-jammy AS jdk
FROM mhi2q-evo-host-tests:latest
COPY --from=jdk /opt/java/openjdk /opt/java/openjdk
ENV JAVA_HOME=/opt/java/openjdk

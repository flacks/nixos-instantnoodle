//! Exercise the real monitor against an isolated BlueZ D-Bus service.
#![allow(dead_code)]
#[path = "../src/bluez.rs"]
mod bluez;
mod aap {
    pub const APPLE_COMPANY_ID: u16 = 0x004c;
    pub const AIRPODS_SERVICE_UUID: &str = "74ec2172-0bad-4d01-8f77-997b2be0722a";
}
use std::{collections::HashMap, sync::{Arc, atomic::{AtomicUsize, Ordering}}, time::Duration};
use tokio::sync::mpsc;
use zbus::{interface, zvariant::OwnedValue};

const ADAPTER: &str = "/org/bluez/hci0";
const DEVICE: &str = "/org/bluez/hci0/dev_02_00_00_00_00_01";

struct Adapter { starts: Arc<AtomicUsize>, stops: Arc<AtomicUsize> }
#[interface(name = "org.bluez.Adapter1")]
impl Adapter {
    #[zbus(property)]
    fn powered(&self) -> bool { true }
    #[zbus(property)]
    fn set_powered(&mut self, _powered: bool) {}
    fn set_discovery_filter(&self, _filter: HashMap<String, OwnedValue>) {}
    fn start_discovery(&self) { self.starts.fetch_add(1, Ordering::SeqCst); }
    fn stop_discovery(&self) { self.stops.fetch_add(1, Ordering::SeqCst); }
}
struct Device { connected: bool }
#[interface(name = "org.bluez.Device1")]
impl Device {
    #[zbus(property)]
    fn connected(&self) -> bool { self.connected }
    #[zbus(property)]
    fn name(&self) -> &str { "AirPods Test" }
    #[zbus(property)]
    fn uuids(&self) -> Vec<String> { vec![] }
}

async fn expect(rx: &mut mpsc::Receiver<bluez::BlueZEvent>, connected: bool) {
    let event = tokio::time::timeout(Duration::from_secs(3), rx.recv()).await
        .expect("connection event missing").expect("monitor ended");
    match event {
        bluez::BlueZEvent::AirPodsConnected(addr) if connected =>
            assert_eq!(addr.to_string(), "02:00:00:00:00:01"),
        bluez::BlueZEvent::AirPodsDisconnected(addr) if !connected =>
            assert_eq!(addr.to_string(), "02:00:00:00:00:01"),
        event => panic!("wrong connection transition: {event:?}"),
    }
}

#[tokio::test]
async fn observes_connections_without_radio_discovery() {
    assert_eq!(std::env::var("AIRPODS_MONITOR_TEST_BUS").as_deref(), Ok("1"));
    let scans = Arc::new(AtomicUsize::new(0));
    let stops = Arc::new(AtomicUsize::new(0));
    let bus = zbus::connection::Builder::address(
            std::env::var("DBUS_SYSTEM_BUS_ADDRESS").unwrap().as_str()).unwrap()
        .name("org.bluez").unwrap()
        .serve_at("/", zbus::fdo::ObjectManager).unwrap()
        .serve_at(ADAPTER, Adapter { starts: scans.clone(), stops: stops.clone() }).unwrap()
        .serve_at(DEVICE, Device { connected: true }).unwrap()
        .build().await.unwrap();
    let (tx, mut rx) = mpsc::channel(16);
    let monitor = tokio::spawn(bluez::monitor(tx));
    expect(&mut rx, true).await;
    tokio::time::sleep(Duration::from_millis(100)).await;
    assert_eq!(scans.load(Ordering::SeqCst), 0, "idle connection monitor started radio discovery");

    let device = bus.object_server().interface::<_, Device>(DEVICE).await.unwrap();
    for connected in [false, true, false, true] {
        let mut guard = device.get_mut().await;
        guard.connected = connected;
        guard.connected_changed(device.signal_emitter()).await.unwrap();
        drop(guard);
        expect(&mut rx, connected).await;
    }
    // Duplicate property changes must not emit duplicate connection events.
    device.get().await.connected_changed(device.signal_emitter()).await.unwrap();
    assert!(tokio::time::timeout(Duration::from_millis(100), rx.recv()).await.is_err());
    bus.object_server().remove::<Device, _>(DEVICE).await.unwrap();
    expect(&mut rx, false).await;
    bus.object_server().at(DEVICE, Device { connected: false }).await.unwrap();
    tokio::time::sleep(Duration::from_millis(100)).await;
    let device = bus.object_server().interface::<_, Device>(DEVICE).await.unwrap();
    let mut guard = device.get_mut().await;
    guard.connected = true;
    guard.connected_changed(device.signal_emitter()).await.unwrap();
    drop(guard);
    expect(&mut rx, true).await;
    assert_eq!(scans.load(Ordering::SeqCst), 0);
    // Explicit discovery for pairing remains available and releases its lease.
    assert!(bluez::quick_pair_scan(0).await.unwrap().is_empty());
    tokio::time::sleep(Duration::from_millis(100)).await;
    assert_eq!(scans.load(Ordering::SeqCst), 1);
    assert_eq!(stops.load(Ordering::SeqCst), 1);
    monitor.abort();
    let _ = monitor.await;
}

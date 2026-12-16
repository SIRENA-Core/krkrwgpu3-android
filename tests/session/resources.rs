//! Reference model for one session/device. A submission or readback owns a
//! strong reference until completion. Retiring a slot blocks new borrows.
use std::sync::Arc;

#[derive(Clone, Copy, PartialEq, Eq)]
enum Kind {
    Window,
    Target,
    View,
}

#[derive(Clone, Copy)]
struct Id {
    session: u64,
    device: u64,
    slot: usize,
    generation: u64,
    kind: Kind,
}

struct Slot<T> {
    generation: u64,
    kind: Kind,
    data: Option<Arc<T>>,
    parent: Option<Id>,
}

struct Table<T> {
    session: u64,
    device: u64,
    slots: Vec<Slot<T>>,
}

impl<T> Table<T> {
    fn insert(&mut self, kind: Kind, data: Arc<T>, parent: Option<Id>) -> Id {
        let slot = self
            .slots
            .iter()
            .position(|s| s.data.is_none() && s.generation < u64::MAX)
            .unwrap_or(self.slots.len());
        let generation = self.slots.get(slot).map_or(1, |s| s.generation + 1);
        let entry = Slot {
            generation,
            kind,
            data: Some(data),
            parent,
        };
        if slot == self.slots.len() {
            self.slots.push(entry);
        } else {
            self.slots[slot] = entry;
        }
        Id {
            session: self.session,
            device: self.device,
            slot,
            generation,
            kind,
        }
    }

    fn lookup(&self, id: Id, expected: Kind) -> Option<Arc<T>> {
        let slot = self.slots.get(id.slot)?;
        if id.session != self.session
            || id.device != self.device
            || id.kind != expected
            || slot.kind != expected
            || slot.generation != id.generation
        {
            return None;
        }
        if let Some(parent) = slot.parent {
            self.lookup(parent, Kind::Target)?;
        }
        slot.data.clone()
    }

    fn view(&mut self, parent: Id) -> Option<Id> {
        let data = self.lookup(parent, Kind::Target)?;
        Some(self.insert(Kind::View, data, Some(parent)))
    }

    fn release(&mut self, id: Id) -> bool {
        if self.lookup(id, id.kind).is_none() {
            return false;
        }
        self.slots[id.slot].data = None;
        for slot in &mut self.slots {
            if slot
                .parent
                .is_some_and(|p| p.slot == id.slot && p.generation == id.generation)
            {
                slot.data = None;
            }
        }
        true
    }
}

#[test]
fn retire() {
    let mut t = Table {
        session: 1,
        device: 3,
        slots: vec![],
    };
    let target = t.insert(Kind::Target, Arc::new(1), None);
    let view = t.view(target).unwrap();
    assert!(t.release(view) && !t.release(view));
    let next = t.view(target).unwrap();
    assert!(
        !t.release(view)
            && !t.release(Id {
                device: 4,
                ..target
            })
    );
    assert!(!t.release(Id {
        session: 2,
        ..target
    }));
    assert!(t.lookup(next, Kind::Window).is_none());
    let read = t.lookup(next, Kind::View).unwrap();
    let weak = Arc::downgrade(&read);
    assert!(t.release(target) && !t.release(next));
    assert!(t.view(target).is_none() && t.lookup(next, Kind::View).is_none());
    let window = t.insert(Kind::Window, Arc::new(2), None);
    assert_eq!(window.slot, target.slot);
    assert_eq!(*read, 1);
    drop(read);
    assert!(weak.upgrade().is_none());
}

#[derive(Default)]
struct FirstFrame {
    candidate: Option<(u64, u64, u64)>,
    ready: bool,
}

impl FirstFrame {
    fn submit(&mut self, id: (u64, u64, u64), game: bool, submitted: bool, presented: bool) {
        if game && submitted && presented && !self.ready {
            self.candidate = Some(id);
        }
    }
    fn confirm(&mut self, id: (u64, u64, u64)) -> bool {
        if self.ready || self.candidate != Some(id) {
            return false;
        }
        self.ready = true;
        true
    }
}

#[test]
fn first_frame() {
    let mut f = FirstFrame::default();
    for (game, submit, present) in [
        (false, true, true),
        (true, false, false),
        (true, true, false),
    ] {
        f.submit((1, 1, 1), game, submit, present);
        assert!(!f.confirm((1, 1, 1)));
    }
    f.submit((1, 1, 2), true, true, true);
    f = FirstFrame::default(); // output destroyed
    assert!(!f.confirm((1, 1, 2)));
    f.submit((1, 2, 3), true, true, true);
    assert!(!f.confirm((1, 1, 2)) && f.confirm((1, 2, 3)) && !f.confirm((1, 2, 3)));
}

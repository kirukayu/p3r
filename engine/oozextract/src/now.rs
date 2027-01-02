//! Not the author's: the one thing the library takes of the crate "futures", so that it does not need it. Nothing here ever waits.
use std::future::Future;
use std::pin::pin;
use std::task::{Context, Poll, Waker};

pub(crate) trait Now: Future + Sized {
    fn now_or_never(self) -> Option<Self::Output> {
        match pin!(self).poll(&mut Context::from_waker(Waker::noop())) {
            Poll::Ready(v) => Some(v),
            Poll::Pending => None,
        }
    }
}

impl<F: Future> Now for F {}

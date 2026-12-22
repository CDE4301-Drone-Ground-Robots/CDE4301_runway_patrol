import { PanelExtensionContext, Topic } from "@foxglove/extension";
import { useEffect, useLayoutEffect, useRef, useState } from "react";
import { TopicSample } from "../types/ros";

export interface TopicTrackerState {
  samples: Record<string, TopicSample<unknown>>;
  availableTopics: ReadonlyArray<Topic>;
  nowMs: number;
}

/**
 * Reusable hook that subscribes to a list of ROS topics via the official
 * Foxglove PanelExtensionContext, tracks message rate (Hz), arrival timestamp
 * for freshness checks, and triggers a periodic clock tick so stale indicators
 * update even when messages stop arriving.
 */
export function useFoxgloveTopics(
  context: PanelExtensionContext,
  topics: string[],
  tickMs = 500
): TopicTrackerState {
  const [samples, setSamples] = useState<Record<string, TopicSample<unknown>>>({});
  const [availableTopics, setAvailableTopics] = useState<ReadonlyArray<Topic>>([]);
  const [nowMs, setNowMs] = useState<number>(() => Date.now());
  const [renderDone, setRenderDone] = useState<(() => void) | undefined>();

  const rateWindowRef = useRef<Record<string, number[]>>({});
  const topicsKey = topics.filter(Boolean).sort().join("|");

  useLayoutEffect(() => {
    const validTopics = topics.filter(Boolean);
    context.subscribe(validTopics.map((topic) => ({ topic })));

    context.watch("topics");
    context.watch("currentFrame");

    context.onRender = (renderState, done) => {
      setRenderDone(() => done);

      if (renderState.topics) {
        setAvailableTopics(renderState.topics);
      }

      if (renderState.currentFrame && renderState.currentFrame.length > 0) {
        const arrival = Date.now();
        const updates: Record<string, TopicSample<unknown>> = {};

        for (const ev of renderState.currentFrame) {
          const t = ev.topic;
          let win = rateWindowRef.current[t];
          if (!win) {
            win = [];
            rateWindowRef.current[t] = win;
          }
          win.push(arrival);
          const cutoff = arrival - 3000;
          while (win.length > 0 && win[0] < cutoff) {
            win.shift();
          }
          let hz = 0;
          if (win.length >= 2) {
            const spanS = (win[win.length - 1] - win[0]) / 1000;
            hz = spanS > 0.05 ? (win.length - 1) / spanS : 0;
          } else if (win.length === 1) {
            hz = 1;
          }

          updates[t] = {
            msg: ev.message,
            receivedAtMs: arrival,
            hz,
            count: (updates[t]?.count ?? 0) + 1,
          };
        }

        setSamples((prev) => {
          const next = { ...prev };
          for (const [k, v] of Object.entries(updates)) {
            next[k] = {
              ...v,
              count: (prev[k]?.count ?? 0) + v.count,
            };
          }
          return next;
        });
      }
    };

    return () => {
      context.onRender = undefined;
      context.unsubscribeAll();
    };
  }, [context, topicsKey]);

  useEffect(() => {
    renderDone?.();
  }, [renderDone]);

  useEffect(() => {
    const id = window.setInterval(() => setNowMs(Date.now()), tickMs);
    return () => window.clearInterval(id);
  }, [tickMs]);

  return { samples, availableTopics, nowMs };
}

<!--
  A screenshot slot. Put the image in docs/public/screenshots/ and add src:
    <Screenshot name="golf-tee.png" caption="On the tee" />            placeholder
    <Screenshot name="golf-tee.png" src caption="On the tee" />        shows the image
-->
<script setup>
import { withBase } from 'vitepress'
defineProps({ name: { type: String, required: true }, caption: String, src: { type: Boolean, default: false } })
</script>

<template>
  <figure class="shot">
    <img v-if="src" :src="withBase(`/screenshots/${name}`)" :alt="caption || name" />
    <div v-else class="shot-empty">
      <span>Screenshot wanted</span>
      <code>screenshots/{{ name }}</code>
    </div>
    <figcaption v-if="caption">{{ caption }}</figcaption>
  </figure>
</template>
